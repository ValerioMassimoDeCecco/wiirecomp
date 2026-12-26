# Piano per la parità visiva con la Wii

**Stato: parità 1:1 non raggiunta.** Questo documento non la dichiara raggiunta e non la promette:
definisce che cosa significherebbe misurarla, elenca i gap verificati nel codice con la loro
posizione, propone un ordine di lavoro con stime.

> **Nota di metodo.** Oggi la distanza dalla resa della console è nota *qualitativamente*, non
> numericamente: non esiste alcun harness che confronti frame. Il primo deliverable di questo
> piano non è quindi un fix, è **la misura** (fase F0). Senza quella, ogni affermazione sulla
> fedeltà visiva — in un senso o nell'altro — resta un'opinione.

## 0. Stato di attuazione

| Fase | Stato | Che cosa esiste oggi nel codice |
| :--- | :--- | :--- |
| **F0 — harness** | **parziale** | `tools/frame_diff.py` (BMP/PNG, allineamento ±N px, MAE/RMSE/P99, quote entro 1/2/4/8 LSB, errore strutturale, SSIM, errore pesato Y'CbCr) con `--selftest` in CI; cattura deterministica nel runtime: `WII_DUMP_FRAME=<N>`, `WII_XFB_DUMP=<path>`, `WII_QUIT_AFTER=<N>`. **fatto** `WII_INPUT_SCRIPT=<file>`: sequenza di stati controller per frame (una maschera esadecimale per riga), sovrascrive tastiera/mouse per il controller slot 0; test in `tests/test_input_script.cpp`. **Manca** la baseline CSV: richiede la build Windows, un DOL sintetico (S1–S5) e le catture Dolphin pinnate |
| **F1 — filtro + dither** | **fatto** | filtro bilineare a 4 tap su `TX_SETMODE0` (`mag_filter` bit 4, `min_filter` bit 7) e dithering 2x2 Bayer con quantizzazione RGBA6 su `CMODE0` bit 2; test in `tests/test_gx_visual.cpp` |
| **F2 — mip/LOD** | **fatto** | decodifica `TX_SETMODE0` (filtri mag/min/mip, `diag_lod`, `lod_bias` s2.5, `max_aniso`, `lod_clamp`) e `TX_SETMODE1` (min/max LOD) per tutte le 8 texture; catena mip decodificata e cache per livello; `CalculateLod`/`SampleMipFp` in `EvaluateTEV` (6/10 arg) e nel rasterizer, inclusi i percorsi indiretti; test in `tests/test_gx_visual.cpp` e `tests/test_gx_runtime.cpp`. **Limiti**: TCG scale (`BP 0x30-0x3F`) non decodificato (scala auto = dimensioni texture), filtro isotropico (`max_aniso` letto ma non applicato), `indUtcLod` non risolto; baseline S3 non ancora misurata |
| **F3 — formato EFB + copy filter** | **parziale** | le scritture EFB quantizzano RGB8, RGBA6 e RGB565; la copia XFB applica il filtro verticale. Restano la reinterpretazione al cambio formato, il filtro per le texture e la scala verticale |
| **F4 — fill rule e split dei quad** | da fare | — |
| **F5 — gamma e catena colore** | da fare | — |
| **F6 — presenter (rescale, deinterlace, formati)** | da fare | — |

F1 e F2 chiudono **G1**, **G2** e **G3** con i limiti annotati per F2: non sono una dichiarazione
di parità, e i livelli L1/L2 restano non misurati finché F0 non produce la baseline. In
particolare S3 (mip/LOD) non è ancora confrontata con Dolphin o hardware.

---

## 1. Che cosa significa "parità 1:1"

"1:1" viene usato per tre cose diverse che vanno tenute separate, altrimenti non è verificabile.

| Livello | Definizione operativa | Criterio misurabile (proposta) | Realistico? |
| :--- | :--- | :--- | :--- |
| **L0 — geometrica** | Stessa geometria, stessa occlusione, stessi colori "a grandi aree": nessun triangolo mancante, nessun oggetto assente, nessun ordine di disegno sbagliato | dopo allineamento ±3 px: area con errore >16 su un canale < 1% della scena, e nessuna regione connessa > 0,1% dell'immagine | **Sì**, ed è il livello da dichiarare come obiettivo a breve |
| **L1 — di shading (statico)** | Su una scena ferma, la stessa superficie ha lo stesso colore a meno di arrotondamenti: filtro texture, mip, TEV, blend, dithering | ≥ 99% dei pixel con errore ≤ 1 LSB per canale; ≥ 99,9% con errore ≤ 2; media assoluta < 0,5 LSB | **Sì**, ma richiede i gap G1–G6 |
| **L2 — di shading (dinamico)** | Come L1 ma su frame in movimento, dove conta anche il campionamento temporale (LOD, aliasing, shimmering) | come L1 su 30 frame consecutivi di una scena deterministica | Difficile: dipende dal determinismo degli input |
| **L3 — bit-exact** | XFB identico byte per byte all'hardware | hash dell'XFB uguale | **Fuori scope**: nessun emulatore/recomp aç conocido lo raggiunge, e serve cattura hardware |

**Riferimenti di confronto**

| Ref | Cosa | Pro | Contro |
| :--- | :--- | :--- | :--- |
| **R1** cattura hardware (Wii + scheda di cattura) | verità assoluta | nessuna divergenza da attribuire all'emulatore di riferimento | costo, scomodità, il segnale video è già passato dall'encoder TV |
| **R2a** Dolphin (backend hardware, impostazioni pinnate) | veloce, ripetibile, disponibile | Dolphin approssima anche lui TEV/EFB: le differenze non sono separabili | buono per L0, ambiguo per L1 |
| **R2b** Dolphin (renderer software) | pensato per l'accuratezza, non per la velocità | lento, non sempre identico all'hardware | **miglior riferimento pratico per L1** |

Decisione (D1): **R2b per L1**, R1 solo per chiudere le dispute residue sui pixel di bordo.
Se il confronto è con Dolphin, va detto che è un confronto con un'altra approssimazione, non con
la console.

---

## 2. Come si misura: harness di confronto frame

### 2.1 Cosa esiste già

| Pezzo | Dove | Stato |
| :--- | :--- | :--- |
| Dump del frame presentato in BMP (post YUYV→RGBA, a risoluzione XFB, **prima** del rescale D3D12) | `WII_PRESENT_DUMP`, `include/native_renderer_d3d12.hpp` (`SaveRgbaBmp`), `src/runtime/native_main.cpp:226-232` | esiste, ma throttled a 500 ms e sovrascrive sempre lo stesso file |
| Screenshot BMP (`native_screenshot.bmp`, `WII_SCREENSHOT_PATH`) | `src/runtime/native_main.cpp:100-175` | esiste, ma **converte anche lui** YUYV→RGBA con una seconda implementazione: non è l'XFB grezzo |
| Dipendenze grafiche per il determinismo | `WII_SSAA` (`native_main.cpp:206-210`, default 1 = nativo), `WII_DEINTERLACE` | esistono |
| Log di esecuzione versionati come evidenza | `docs/evidence/*.log` | esistono |

### 2.2 Cosa va aggiunto al runtime (fase F0, codice)

Nessuna di queste voci cambia il rendering: servono solo a rendere confrontabile ciò che il
rendering produce.

1. **fatto** `WII_DUMP_FRAME=<N>` — scrive il frame presentato **solo** al frame N (confronto su
   `curXfbSeq`), una volta sola: `g_Renderer.DumpNextPresentedFrame` toglie il throttle di 500 ms.
2. **fatto** `WII_XFB_DUMP=<path>` — dump dell'XFB **raw** (YUYV) più un `.txt` con le dimensioni
   (`SaveXfbRaw` in `native_main.cpp`): confronto a monte del presenter, per separare gli errori del
   rasterizer da quelli della conversione colore.
3. **fatto** `WII_QUIT_AFTER=<N>` — uscita dopo N frame XFB presentati (deterministica, al posto di
   `WII_EXIT_MS`, che è temporale).
4. **fatto** Input deterministico (`WII_INPUT_SCRIPT=<file>`) — sequenza di stati controller per frame (una maschera esadecimale per riga). Sovrascrive tastiera/mouse per il controller slot 0; test in `tests/test_input_script.cpp`. Senza questo, solo le scene statiche (menu, homebrew, scene sintetiche) sono confrontabili.
5. (Opzionale) `WII_FRAME_HASH=1` — hash dell'XFB per frame nel log: permette di verificare il
   determinismo prima ancora del confronto (due run devono produrre gli stessi hash).

### 2.3 Come si cattura il riferimento

Impostazioni Dolphin da fissare e documentare **una volta**, in `docs/evidence/dolphin-settings.md`:

| Voce | Valore | Perché |
| :--- | :--- | :--- |
| Internal Resolution | 1x (nativa) | confrontare con l'EFB 640×480/640×528, non con un upscale |
| Anti-Aliasing / Post-processing | nessuno | il runtime non ha MSAA (`native_renderer_d3d12.hpp:216`, `SampleDesc.Count = 1`) |
| Texture Filtering | "Default" e, in una seconda passata, "Nearest" | separa l'effetto del filtro dal resto |
| Anisotropic Filtering | 1x | idem |
| Scaled EFB Copy | off | il runtime non fa scale sulle copie |
| Skip EFB Access / Store XFB | off / immediato | il gioco deve vedere la GPU "vera" |
| Aspect ratio | stesso valore del runtime (`ForceWide` / aspect dai registri VI) | il letterbox deve coincidere (`wii_types.hpp:233`) |
| Deinterlacing | coerente con `WII_DEINTERLACE` (`weave` ↔ "none"/progressivo) | altrimenti si confrontano due deinterlacciamenti |
| Renderer | **Software** per L1, hardware per L0 | vedi §1 |

### 2.4 Le scene di test

Priorità alle scene **deterministiche**: isolate, una feature ciascuna, riproducibili senza input.

| # | Scena | Feature isolata | Come si produce |
| :--- | :--- | :--- | :--- |
| S1 | Barre di colore + rampe R/G/B | precisione EFB, dithering | DOL sintetico (`tools/generate_test_dol.py`, da estendere) |
| S2 | Quad texturizzato ruotato con atlante di glifi | filtro texture (bilineare), point vs linear | DOL sintetico |
| S3 | Griglia prospettica grande su piano | selezione mip + LOD bias | DOL sintetico |
| S4 | Gradiente verticale a 16 livelli con fog | dithering + LUT fog | DOL sintetico |
| S5 | Due quad alpha-blended sovrapposti e un bordo condiviso | ordine, blend rounding, regola di riempimento | DOL sintetico |
| S6 | Console libogc (testo 1 px) | glifi, woven/bob, filtri | homebrew Choices (`docs/COMPATIBILITY.md`) |
| S7 | Menu statico FIFA 15 | integrazione reale, scena complessa | gioco, senza input |

S1–S5 valgono più di S7 per il lavoro tecnico: un errore di dithering o di filtro si vede in una
scena sintetica e si nasconde in una scena di gioco.

### 2.5 La metrica

Tool proposto: `tools/frame_diff.py`, **solo standard library** (decodifica BMP nativa; PNG via
`zlib`; nessuna dipendenza nuova). Input: due immagini (+ eventuale maschera), output: CSV +
immagine di diff.

| Metrica | Perché |
| :--- | :--- |
| allineamento ottimo (dx, dy ∈ [−3, +3], minimo MAE) | separa "geometria spostata di 1 px" da "shading sbagliato" |
| MAE / RMSE per canale | errore medio |
| percentile 99 dell'errore assoluto | cattura le code, non solo la media |
| % pixel con errore max-canale ≤ 1, ≤ 2, ≤ 4, ≤ 8 | è il criterio di L1 |
| % pixel con errore > 16, **dopo dilatazione dei bordi di 1 px** | è il criterio di L0 (bordi esclusi) |
| SSIM su luminanza | percezione, non solo LSB |
| errore in Y'CbCr, con peso ridotto alla crominanza | una differenza di 4:2:2 pesa meno di una di luminanza |

Le soglie di §1 sono **proposte da calibrare** sui primi risultati: la prima misura serve anche a
stabilire quale tolleranza è ragionevole per questa pipeline.

---

## 3. Gap verificati nel codice

Impatto: **A** = si vede subito a occhio nudo; **B** = si vede in scene specifiche; **C** = solo
in misura. Stime in giorni-uomo, indicative.

| ID | Sintomo visibile | Causa nel codice | Impatto | Stima | Test che lo prova |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **G1** ~~banding~~ **chiuso (F1)** | Banding su cieli, nebbia, gradienti dei menu: il dithering hardware non c'era | il bit `dither` sta in `CMODE0` (BP 0x41, **bit 2**), non in `GENMODE`, e non era letto. Ora `include/gx_fifo.hpp` lo decodifica e applica la matrice 2x2 Bayer con quantizzazione RGBA6 su `WriteColorEFB` (`ApplyEfbDither`, test in `tests/test_gx_visual.cpp`) | A | 1–2 g | S4 |
| **G2** ~~filtro texture~~ **chiuso (F1/F2)** | Testo e HUD sfocati o "a blocchi" rispetto alla console; glifi 1 px che si spezzano | `TX_SETMODE0` era letto solo per `wrapS`/`wrapT` e il campionamento era `floor(u·W)`. Ora decodifica anche `mag_filter` (bit 4), `min_filter` (bit 7) e il filtro mip; il campionamento usa 4 tap bilineari con mezzo texel di offset (`SampleBilinearFp`) e, con mip attive, seleziona il livello con LOD da derivate (`SampleTextureDeriv`/`SampleMipFp`). Il percorso bilineare copre il fast path a texture singola e il percorso mip-aware (anche multi-textura/indiretto); i draw multi-textura senza mip restano point-sampled. Limiti F2: scala TCG non decodificata, filtro isotropico, `indUtcLod` non risolto | A | 5–8 g | S2, S6 |
| **G3** ~~aliasing/shimmering mip~~ **chiuso (F2)** | Aliasing e shimmering su pavimenti/terreni in movimento: nessun mip | `TX_SETMODE0` decodifica `mipmap_filter`, `diag_lod`, `lod_bias` (s2.5), `max_aniso` e `lod_clamp`; `TX_SETMODE1` decodifica `min_lod`/`max_lod`. La catena mip è decodificata/cachata per livello e `CalculateLod`/`SampleMipFp` selezionano il livello (point o linear) in `EvaluateTEV` e nel rasterizer, inclusi i percorsi indiretti. Restano anisotropia, scala TCG e `indUtcLod`; baseline S3 non misurata | A | 3–5 g | S3 |
| **G4** **parziale** | Nitidezza/sfarfallio diversi in interlacciato; il testo "vibra" come non dovrebbe | La copia XFB usa i coefficienti verticali BP 0x53/0x54 con clamp ai bordi. Restano filtro delle copie texture, scala verticale e confronto con hardware | B | 3–5 g | S6, test FIFO in `tests/test_gx_visual.cpp` |
| **G5** | Colori globalmente più chiari/scuri o contrastati se il gioco imposta gamma ≠ 1 | nessuna gestione gamma in tutta la catena (nessuna occorrenza di `gamma`); i campi gamma/deflicker di `VI_DISPLAY_CONFIG` non sono applicati dal presenter | B | 2–3 g | S1 |
| **G6** **parziale** | Sfumature troppo fini e assenza di dithering conseguente | `efbPixelFormat` quantizza ora le scritture RGB8, RGBA6 e RGB565 nei percorsi generici e ottimizzati. Il formato e il dither sono salvati per i triangoli accodati. Restano la reinterpretazione al cambio di formato e il confronto con l'hardware | B | 3–4 g | S1, S5 |
| **G7** | Differenze di 1 LSB su superfici illuminate o sfumate | catena TEV/interpolazione in interi con arrotondamenti propri (`EvaluateTEV*`, `RunScanlinePE`); non è mai stata confrontata con l'hardware | C→B | 2–4 g (misura) | S1, S4 |
| **G8** | Immagine più morbida di Dolphin quando la finestra non è alla risoluzione nativa | sampler `D3D12_FILTER_MIN_MAG_MIP_LINEAR` (`include/native_renderer_d3d12.hpp:137`) + letterbox (`:555`, `include/wii_types.hpp:233`) | B | 0,5–1 g | S2 a 2 risoluzioni |
| **G9** | Righe orizzontali "a pettine" in movimento dove Dolphin mostra altro | deinterlacciamento `weave` per default (`include/wii_types.hpp:257-284`, `native_renderer_d3d12.hpp:463-476`) | B | 0,5 g (opzione) | S6 |
| **G10** | Bordi di 1 px, cuciture visibili tra triangoli adiacenti, doppio blend su spigoli | regola di riempimento propria del rasterizer (`RasterizeTriSlice`, `include/gx_fifo.hpp:3069+`), non caratterizzata rispetto all'hardware | B | 3–5 g | S5 |
| **G11** | Interpolazione diversa lungo la diagonale dei quad | quad divisi in `(0,1,2)+(0,2,3)` (`include/gx_fifo.hpp:1382-1386`); la triangolazione hardware/Dolphin va verificata, non assunta uguale | C→B | 0,5–2 g | S2, S5 |
| **G12** | Piccole differenze su texture CMPR/I4/CI14X2 | decodifica formati (`ComputeTextureByteLen`, decoder) non confrontata con l'hardware su tutti i casi di bordo | C | 1–2 g | S2 |
| **G13** | Differenza di colore sistematica su tutto il frame | conversione colore: EFB→XFB in BT.601 studio-swing con media di crominanza (`gx_fifo.hpp:3584-3596`), XFB→RGBA in `include/wii_types.hpp:290+`; nessuna conversione sRGB/gamma da nessuna parte | C→B | 1–2 g | S1 |
| **G14** | Il BMP salvato dal runtime può differire dal frame presentato se le due conversioni divergono | la conversione YUYV→RGBA è implementata **due volte**: `ConvertXfbToRgba` (`include/wii_types.hpp:290+`, usata dal presenter) e `SaveXfbBmp` (`src/runtime/native_main.cpp:100-175`, usata dagli screenshot). Oggi fanno la stessa aritmetica, ma nulla le tiene allineate | C | 0,5 g | confronto dei due dump |

**Imprecisione documentale collegata (non un gap visivo):** il README descrive la presentazione
come "fullscreen quad converting the XFB from YUYV 4:2:2 to RGBA"; in realtà la conversione
YUYV→RGBA è fatta **sulla CPU** (`ConvertXfbToRgba`, `include/wii_types.hpp:290`) e lo shader
(`native_renderer_d3d12.hpp:183-187`) è un semplice sampler. Va corretto quando si tocca il README.

---

## 4. Ordine di lavoro

| Fase | Contenuto | Dipende da | Criterio di uscita |
| :--- | :--- | :--- | :--- |
| **F0** | Misura: dump per-frame + XFB raw + `tools/frame_diff.py` + scene S1–S5 estese in `tools/generate_test_dol.py` | — | un report CSV riproducibile per S1–S5 con numeri di partenza (la "baseline" ufficiale) |
| **F1** **fatto** | G2 + G1: filtro bilineare e dithering | F0 | S2 e S4 passano da "molto diversi" a ≥ 99% pixel entro 2 LSB — criterio **non ancora misurato**: la baseline è F0 |
| **F2** **fatto** | G3: selezione mip + LOD bias | F1 | Implementazione e test helper/runtime in `tests/test_gx_visual.cpp` e `tests/test_gx_runtime.cpp`. Criterio S3 (errore medio < 1 LSB, shimmering assente su 30 frame) **non ancora misurato**: la baseline è F0. Restano TCG scale non decodificato, filtro isotropico (`max_aniso` letto ma non applicato), `indUtcLod` non risolto |
| **F3** | G6 + G4: quantizzazione EFB per formato, filtro di copia | F1 | S1/S5/S6: nessuna differenza > 2 LSB su superfici piatte |
| **F4** | G10 + G11: regola di riempimento e triangolazione dei quad | F0 | S5: differenze confinate ai bordi, ≤ 1 px, e solo dove lo sono anche in Dolphin |
| **F5** | G5 + G13: gamma VI e catena colore | F1 | S1: errore per canale ≤ 1 LSB su barre di colore |
| **F6** | G8 + G9: opzioni del presenter (`nearest`/`linear`, deinterlace) + G12 | F1 | confronti ripetibili a 1x e a 2x, senza ambiguità di filtro |

Ordine scelto perché: F0 rende ogni altra fase misurabile; F1–F2 coprono la maggior parte della
differenza *percepita* (testo e gradienti); F3–F5 sono precisione; F6 sono opzioni di confronto.

**Costo prestazionale da dichiarare:** filtro bilineare + mip nel rasterizer software costano
(tipicamente 20–40% di fill rate in più). Decisione (D3): opzione esplicita `gx_filter=hw|fast`
(override `WII_GX_FILTER`, alias legacy `WII_TEX_FILTER=nearest`), implementata in
`include/config_manager.hpp` e applicata da entrambi i runtime. `hw` (default, comportamento
attuale) segue i bit `TexMode0`; `fast` forza il point sampling del livello 0. La misura FPS di F1
che deve confermare il default resta da fare: la parità visiva e il frame rate sono un trade-off,
non un assioma.

---

## 5. Rischi e limiti del piano

* **Il riferimento non è la console.** Anche Dolphin software renderer sbaglia qualcosa: una
  differenza residua non dimostra un difetto del runtime.
* **Il segnale della console è già filtrato** dall'encoder video: una cattura hardware (R1) non è
  l'XFB, quindi nemmeno R1 è "bit-exact" rispetto al buffer che il gioco scrive.
* **Determinismo.** Senza input script e senza flush per-frame, i confronti su scene di gioco non
  sono ripetibili; per questo S1–S5 precedono S7.
* **Le soglie sono proposte, non verificate.** Vanno calibrate sulla prima baseline: potrebbero
  rivelarsi troppo strette (se il rasterizer arrotonda diversamente) o troppo larghe.
* **Due implementazioni della stessa conversione** (presenter e screenshot): vanno unificate o testate insieme, altrimenti i confronti fatti sui BMP non descrivono ciò che si vede a schermo.
* **Una parte delle differenze è invisibile alla metrica** (ordine di trasparenze, popping di LOD):
  serve anche l'occhio, su un numero piccolo di scene scelte.
* **Non è detto che la parità sia la priorità giusta.** Con un solo titolo e una GPU software,
  spostare 10 giorni su filtro+mip può valere meno che aggiungere un secondo gioco: la decisione
  di prodotto (D5) è F0 prima, poi F3–F6; il secondo titolo si rivaluta sulla baseline.

---

## 6. Come *non* si raggiunge la parità

* ritoccare i colori a occhio su un singolo gioco (si rompe su un altro, e non è misurabile);
* alzare `WII_SSAA` per mascherare l'assenza di filtro e mip (cambia la risoluzione interna e
  peggiora il confronto con l'EFB nativo);
* dichiarare "parità" sulla base di un bounding box del testo (geometria ≠ shading);
* confrontare a risoluzioni di finestra diverse o con filtri diversi tra runtime e riferimento.

---

## 7. Decisioni (chiuse)

| ID | Domanda | Decisione |
| :--- | :--- | :--- |
| **D1** | Riferimento ufficiale: Dolphin software renderer (R2b) o cattura hardware (R1)? | **R2b** (Dolphin software renderer) per L1; **R1** solo per le dispute residue sui pixel di bordo |
| **D2** | Livello obiettivo dichiarato nel README: L0 o L1? | **L0** (parità geometrica) come obiettivo a breve dichiarato nel README, **L1** (shading statico) come direzione; **L3** (bit-exact) fuori scope |
| **D3** | Filtro/mip sempre attivi o dietro flag? | flag `gx_filter=hw|fast` (env `WII_GX_FILTER`, legacy `WII_TEX_FILTER=nearest`), implementato; default attuale `hw` (segue `TexMode0`), `fast` = point sampling livello 0; la misura FPS di F1 resta da fare per confermare il default |
| **D4** | Golden images in repo? | no: solo metriche + hash + log in `docs/evidence/`; le immagini pesano e invecchiano |
| **D5** | Parità visiva ora, o prima un secondo titolo? | **F0 prima** (la baseline serve in entrambi i casi), poi priorità a **F3–F6** (parità visiva); il secondo titolo si rivaluta dopo la baseline |

---

## 8. Evidenze (verificabili)

| Riferimento | Cosa dimostra |
| :--- | :--- |
| `include/gx_fifo.hpp` (`ditherEnabled`, `ApplyEfbDither`) | `CMODE0` bit 2 decodificato e applicato con matrice 2x2 Bayer + quantizzazione RGBA6 (F1) |
| `include/gx_fifo.hpp` (`TX_SETMODE0`/`TX_SETMODE1`) | wrap, `mag_filter`/`min_filter`/`mipmap_filter`, `diag_lod`, `lod_bias`, `max_aniso`, `lod_clamp`, `min_lod`/`max_lod` decodificati (F1/F2) |
| `include/gx_fifo.hpp` (`SampleBilinearFp`, `SampleTextureDeriv`, `SampleMipFp`) | bilineare 4-tap e selezione mip con LOD da derivate; point sampling legacy per filtro disabilitato/non-mip |
| `include/gx_fifo.hpp:135,878,3605` | `efbPixelFormat` usato solo per l'alpha in copia |
| `include/gx_fifo.hpp:1382-1386` | suddivisione dei quad in due triangoli `(0,1,2)+(0,2,3)` |
| `include/gx_fifo.hpp:3584-3596` | encoding EFB→XFB YUYV (BT.601 studio-swing, crominanza mediata) |
| `include/gx_fifo.hpp:3069+` | setup del rasterizer software (regola di riempimento propria) |
| `include/wii_types.hpp:290+` | conversione XFB→RGBA su CPU (usata dal presenter) |
| `src/runtime/native_main.cpp:100-175` | seconda conversione XFB→RGBA, per gli screenshot BMP |
| `include/native_renderer_d3d12.hpp:137` | sampler `MIN_MAG_MIP_LINEAR` (rescale bilineare) |
| `include/native_renderer_d3d12.hpp:183-187,216` | shader passthrough, nessun MSAA (`SampleDesc.Count = 1`) |
| `include/wii_types.hpp:233,257-284` | letterbox e mappatura weave/bob |
| `src/runtime/native_main.cpp:206-232` | `WII_SSAA`, `WII_PRESENT_DUMP` (throttle 500 ms) |
| `include/gx_fifo.hpp` (`copyFilterLo`, `copyFilterHi`) | filtro verticale EFB→XFB; gamma e filtro delle copie texture ancora da implementare |
| `include/gx_fifo.hpp` (`ApplyEfbDither`, `SampleBilinearFp`, `magFilter`/`minFilter`, `ditherEnabled`) | **F1**: dither RGBA6 e filtro bilineare applicati |
| `include/gx_fifo.hpp` (`CalculateLod`, `SampleMipFp`, `SampleTextureDeriv`, `mipmapFilter`, `lodBias`, `minLod`/`maxLod`) | **F2**: selezione mip point/linear, LOD bias e clamp; restano TCG scale, anisotropia e `indUtcLod` |
| `tests/test_gx_visual.cpp` | test di dither, quantizzazione e scritture EFB via FIFO (blend, alpha, texture e clear), bilineare e helper mip/LOD |
| `tests/test_gx_runtime.cpp` | test runtime F2: decode BP, cache mip/truncation, invalidazione copie, `EvaluateTEV`, indiretto e raster mip |
| `tools/frame_diff.py` | confronto frame con `--selftest` (round-trip BMP/PNG, allineamento, metriche) eseguito in CI |
| `src/runtime/native_main.cpp` (`SaveXfbRaw`, `WII_DUMP_FRAME`, `WII_QUIT_AFTER`) | cattura deterministica dell'XFB grezzo |
| `include/config_manager.hpp` (`gxFilter`, `ResolveGxFilterMode`, `GxFilterFollowsHardware`) e `src/runtime/native_main*.cpp` | flag `gx_filter=hw|fast` / `WII_GX_FILTER`, alias legacy `WII_TEX_FILTER=nearest` (D3) |

Comandi per ricontrollare:

```bash
grep -n "ditherEnabled\|ApplyEfbDither" include/gx_fifo.hpp   # dither: CMODE0 bit 2
grep -n "magFilter\|SampleBilinearFp" include/gx_fifo.hpp      # filtro: TX_SETMODE0 bit 4/7
grep -n "CalculateLod\|SampleMipFp\|mipmapFilter" include/gx_fifo.hpp  # F2: mip/LOD (TCG scale e indUtcLod fuori)
grep -n "copyFilterLo\|copyFilterHi" include/gx_fifo.hpp     # filtro di copia XFB
grep -rn -i "gamma" include/ src/                           # gamma da verificare
grep -n "MIN_MAG_MIP_LINEAR\|SampleDesc.Count" include/native_renderer_d3d12.hpp
```
