# Compatibilità

Stato dei titoli verificati. Una riga per gioco, nessuna stima: se un titolo non è elencato,
non è stato provato. La composizione del runtime è in
[README → What actually runs](../README.md#-what-actually-runs);
il modello di esecuzione in [EXECUTION_MODEL.md](EXECUTION_MODEL.md).

| Gioco | Regione/versione | Stato | Motore usato | Ultima verifica | Note |
| :--- | :--- | :--- | :--- | :--- | :--- |
| FIFA 15 – Legacy Edition | EUR (De,Es,It) | giocabile | AOT | 2026-12-07 | titolo di riferimento; hook libogc 0/41 |
| Choices (homebrew, aves145) | DOL v1.2-wii, libogc 3.1.0 | giocabile | AOT | 2026-12-15 | verificato contro Dolphin 2603a: titolo → gameplay (Round) con input da tastiera; presentazione ForceWide con aspect dai registri timing VI. La verifica è **geometrica, non pixel-per-pixel**: a parità di finestra il bounding box del testo coincide e la console libogc è presentata woven (senza righe spente), ma non sono stati misurati scostamenti cromatici né il dettaglio delle texture: all'epoca della verifica filtro e mip erano assenti, in seguito è stato aggiunto il filtro bilineare (`GX_LINEAR`) mentre la selezione dei mip resta assente. Parità visiva non raggiunta: [visual-parity-plan.md](visual-parity-plan.md); log in `evidence/dol-choices-run.log` |

"Giocabile" significa: supera le schermate legali, arriva al gameplay e resta sopra i 30 FPS
sulla macchina di sviluppo. Non significa che ogni modalità sia stata provata, né che la resa
visiva coincida con quella della console: la parità visiva **non** è misurata
([visual-parity-plan.md](visual-parity-plan.md)).

## Come segnalare un titolo

Per aggiungere una riga servono quattro cose, tutte riproducibili da chi legge:

1. **DOL o nome esatto del disco** (regione e versione comprese).
2. **Log** della sessione: le righe `[HOOKS]`, `[VI]`, `[PROF]` e l'eventuale `[CRASH]`.
   `native_runtime.log` non è versionato: allega un estratto nel report.
3. **Screenshot** del primo frame di gioco e, se il titolo si blocca, dell'ultimo.
4. **Una riga `[PROF]`** completa, che riporta `steps`, `jit=`, `int=`, `gxRast`, `gxTex`.

Le segnalazioni senza questi quattro elementi non possono essere verificate e non vengono
aggiunte alla tabella. Non esistono percentuali di compatibilità: la tabella cresce solo con
titoli provati.
