# Compatibilità

Stato dei titoli verificati. Una riga per gioco, nessuna stima: se un titolo non è elencato,
non è stato provato. La composizione del runtime è in
[README → Che cosa viene eseguito davvero](../README.md#-che-cosa-viene-eseguito-davvero);
il modello di esecuzione in [EXECUTION_MODEL.md](EXECUTION_MODEL.md).

| Gioco | Regione/versione | Stato | Motore usato | Ultima verifica | Note |
| :--- | :--- | :--- | :--- | :--- | :--- |
| FIFA 15 – Legacy Edition | EUR (De,Es,It) | giocabile | AOT + JIT | 2026-12-07 | titolo di riferimento; hook libogc 0/41 |

"Giocabile" significa: supera le schermate legali, arriva al gameplay e resta sopra i 30 FPS
sulla macchina di sviluppo. Non significa che ogni modalità sia stata provata.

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
