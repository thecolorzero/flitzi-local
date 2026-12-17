# Flitzi Live – Modul für Bitfocus Companion

Steuert die Flitzi-Regie vom Stream Deck (über Companion) – mit Tally (rot = auf Sendung, grün = Vorschau), Redezeit und Programmpunkt auf den Tasten.

**Einspielen (Companion 3.4 oder neuer):** Companion-Oberfläche → *Modules* → *Import module package* → `paket/flitzi-live-1.0.0.tgz` wählen. Danach *Connections* → „Flitzi Live“ hinzufügen.

**Verbinden:** In Flitzi *Control ▾ → Stream Deck · Companion* → Adresse „Zustand als JSON“ kopieren → in der Verbindung bei „Adresse aus Flitzi“ einfügen.

**Fertige Tasten:** *Presets → Flitzi Live*: TAKE, OUT, Alles raus, Schwarz, Q, Cut/Mix/Wipe, Kacheln 1–12 (Vorschau und sofort), Redezeit (zeigt die Zeit, gelb unter 2 min, rot überzogen), Programmpunkte, Folien, Videomaschine (fps, Takt, Dropped).

Neu bauen: `npm i --legacy-peer-deps && npx companion-module-build` (legt die .tgz an).
