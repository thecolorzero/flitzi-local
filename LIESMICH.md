# Flitzi Local – App (Windows)

Flitzi Live als eigenes Programm: startet den lokalen Flitzi-Server (läuft ohne Internet), öffnet die Live-Regie im eigenen Fenster und spricht **DeckLink-Karten direkt** über die Blackmagic-API an.

- **Voraussetzung für DeckLink:** Blackmagic *Desktop Video* installiert (Treiber).
- **Start:** ZIP entpacken, `Flitzi Local.exe` starten. Die Regie öffnet sich direkt.
- **Neue Ordnung (Regie v5):** oben *Datei · Regie · Grafik & Look · Interaktiv*, rechts *Fenster* und ⚙ *Einstellungen*. Ein- und Ausgänge, Sync und Ton über ⚙ im Feld *Ausgänge* (rechts unten).
- **Kameras:** unten in der Regie *+ Eingang*. DeckLink-Eingänge heißen dort „DeckLink … (Nr.) · direkt“; das Format (1080p50, 1080i50, 720p …) wird automatisch erkannt.
- **Keine Nachfragen:** Kamera, Mikrofon und Bildschirme sind in der App freigegeben.
- **Ausgabe-Fenster** (Programm, Stage) auf einem anderen Monitor gehen automatisch ins Vollbild.
- **Ton:** die App öffnet bis zu 16 SDI-Tonkanäle; ist Kanal 1/2 stumm, nimmt sie automatisch das Paar mit Ton.
- **Protokoll:** `%APPDATA%\Flitzi Local\flitzi-local.log` (Start, Treiber, jeder Eingang: Format, kein Signal, Fehler, Tonpegel).
- **Diagnose:** in den Entwicklerwerkzeugen `await fzApp.decklink.probe(5)` (Eingang 6, nur wenn er gerade nicht benutzt wird) – probiert alle Formate durch.
- Tasten: F11 Vollbild · Strg+R neu laden · Strg+Umschalt+F12 Entwicklerwerkzeuge.

Technik: Electron 33, DeckLink über [macadam](https://github.com/Streampunk/macadam) (Apache-2.0), Server = Flitzi Local 1.0.
