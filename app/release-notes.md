Flitzi Local 2.7.0 – Maschine in Profi-Qualität

- Kamera direkt in der Maschine: Ist die Videomaschine an, übernimmt sie SDI-Kameras aus der Regie automatisch (Soundcheck, Delay und SDI-Ton gehen dann)
- Echtzeit-3D-Titel und -Kulissen liegen als Ebene über dem Programm (durchsichtiger Hintergrund)
- 3D: Leuchten (Bloom) und Tiefenschärfe, im Kulissen-Fenster einstellbar
- Skalieren in Sendequalität: vergrößern bicubisch, verkleinern mit Flächenfilter – keine Treppen, kein Flimmern bei 4K-Quellen
- 1080i-Kameras im 50p-Projekt: Zeilensprung wird bewegungsadaptiv aufgelöst, 50 Halbbilder werden 50 Vollbilder
- LUTs (.cube) je Eingang und fürs Programm, mit Stärke (Videomaschine → bei der Kachel bzw. bei Ausgänge)
- Verarbeitung wahlweise in 16 Bit Gleitkomma (keine Stufen bei Verläufen und Überblendungen)
- SDI-Bilder laufen über die Kopier-Einheit der Grafikkarte, parallel zum Mischen
- Shader werden auf der Platte gemerkt – zweiter Start schneller, kein Ruckler beim ersten Einsatz
- Stream und Aufnahme auf einer zweiten NVIDIA-Karte kodieren (Einstellungen → Hardware)
- Lief die Maschine beim Beenden, startet sie beim nächsten App-Start wieder – mit Format, Eingängen, Monitor- und SDI-Ausgängen, LUTs und Programm
- 3D-Kulisse: alte Szene-Dateien werden aufgeräumt (vorher bis zu 700 MB in Minuten), Abbrechen löscht die halbe Datei, Rechnen läuft mit niedrigerer Priorität (keine verlorenen Bilder in der Sendung)
- 3D-Kulisse: Änderungen springen nicht mehr an den Anfang, Textur-Größe „grob“ macht die Muster größer, Textur-Raster passt ins Fenster, 3D-Titel laufen einmal statt in Schleife
- Show-Looks: lange Opener-Titel bei Neon und Bildbox brechen um, Gala Gold passt im Hochformat; ProRes in der App über ffmpeg der App (keine 2-GB-Grenze), landet im Medien-Ordner unter „exporte“
- Kleinigkeiten: Show-Looks oben in der Liste, Suchfeld breiter, Mischpult-Kacheln bleiben im Raster, keine Fehlerflut ohne Event-Server

Flitzi Local 2.6.0 – 3D-Kulisse nativ auf der Grafikkarte

- 3D-Kulisse und 3D-Titel direkt in der Videomaschine: Schrift oder Logo (SVG, AI/PDF, PNG) als echtes 3D, gerechnet auf der Grafikkarte (Direct3D 12) – ohne Browser, im Look der App (Grafik & Look → „3D-Kulisse bauen …“)
- Materialien wie im 3D-Werkzeug (Matt, Lack, Metall, Chrom, Gold, Gebürstet, Perlmutt, Gummi, Leuchten), Texturen mit Relief, Studio-Licht, weiche Schatten, 4-fache Kantenglättung
- Kamera: eine ruhige Fahrt oder 3 Kameras mit Schnitt; 3D-Titel mit Rein, Stehen, Raus
- „Als Video rechnen“ (empfohlen): so schnell die Grafikkarte kann, im Format der Show (50 fps), landet im Ablauf und im Medien-Ordner – durchsichtig als ProRes 4444
- „Echtzeit in den Ablauf“: die Kulisse als Quelle der Maschine, Änderungen sofort drin
- Behoben: Absturz beim Schließen des Kulissen-Fensters, Show-Tafeln fehlten in Regie → Hinzufügen, DeckLink-Kacheln waren winzig, Grafik-Zähler zeigte 0, Windows-Show-Profil fehlte
- Show-Looks: lange Namen und Titel bleiben im Bild, 9:16-Programmtafel einspaltig, Zeilenabstand wirkt überall, ProRes-Export großer Tafeln bricht nicht mehr ab

Flitzi Local 2.5.0 – Show-Looks 2.0, 3D-Kulisse

- 7 neue Show-Looks im Broadcast-Stil: Klinge, Panel, Karten, Neon, Bildbox, Kreis, Gala Gold – ruhiges Messe-Tempo, Bewegung im Hintergrund, eigener Übergang je Look
- Neue Grafiken in jedem Look: Programmtafel (blättert automatisch), Tagesüberblick auf Milchglas, Jetzt/Danach, Präsentiert von, Sponsor im Vollbild, Umfrage-Tafel mit QR, Übergang
- Passt sich an: 16:9, 32:9 (breite LED-Wand) und Hochkant-Stelen; lange Namen werden automatisch kleiner; Zeilenabstand einstellbar
- 3D-Kulisse: riesiges 3D-Wort oder Logo als Hintergrund, 60 Sekunden Kamerafahrt (oder 3 Kameras mit Schnitt), einmal gerechnet – live läuft nur das Video (Grafik & Look → „3D-Kulisse bauen …“)
- Alle bisherigen Vorlagen bleiben erhalten

Flitzi Local 2.4.0 – Mischpult 2, Jingles, Soundcheck

- Neues Mischpult (Taste M): feste Kanalnummern mit eigenem Namen, Farbe und Symbol, Subgruppen als Kanalzüge, 6-Band-EQ mit Spektrum, Solo (PFL/AFL) auf den Kopfhörer, Mute-Gruppen, VCA, Automix, „Nur Pegel“-Ansicht, eigene Ebenen
- N-1 für Anrufer: wie die Sendung ohne den Anrufer oder als eigene Mischung, Talkback nur an die Gegenstelle
- Szenen mit Überblendung, „Szene sicher“ je Kanal, Setlisten; Assistent „Neue Show“ mit 8 Vorlagen
- Jingle-Palette: 9 Tasten je Bank auf dem Ziffernblock, Lautheit angeglichen, einmal/Schleife/halten, an Ablauf-Punkte koppelbar, Stream Deck/MIDI anlernbar
- Virtueller Soundcheck: alle Kanäle aufnehmen und später statt live durchs Pult abspielen
- Handy als eigene Ohr-Mischung oder als ganzes Pult (verschlüsselt), Behringer X-Touch (Mackie Control)
- ASIO-Geräte werden in einem der nächsten Updates unterstützt; bis dahin Ton über Windows-Ton, SDI und NDI

Flitzi Local 2.3.0 – Mischpult, NDI, Feed-Mapping

- Mischpult in der Maschine: Kanalzug je Quelle (Trittschall, Noise Gate, Rauschminderung klassisch oder KI/RNNoise, De-Esser, EQ, Kompressor, Stimm-Effekte, Limiter), jede Funktion mit Erklärung und Verzögerung
- Subgruppen 1–4, Aux 1–4 mit Sends vor/nach Fader, N-1 für Videocalls, Ducking (Hart/Mittel/Weich)
- Summe: Kompressor, Lautheits-Automatik (EBU R128 / Stream / Social), True-Peak-Limiter, Laufzeitausgleich mit dem Bild
- NDI 6: Quellen im Netzwerk als Kacheln, Program/Preview als NDI senden – Ton aus Summe oder Aux (N-1)
- Clips direkt aus dem D3D12-Videodekoder auf der Grafikkarte (H.264/HEVC/AV1/VP9 ohne Kopie, 8/10 Bit)
- Feed-Mapping: eine Leinwand auf mehrere Monitore, SDI und NDI verteilen (Einpassen/Füllen/1:1)
- Windows-Show-Profil: Höchstleistung, Bildschirmschoner und Benachrichtigungen aus, Windows Update pausiert – ein Knopf stellt alles zurück
- Takt-Diagnose: Bei zu langsamen Bildern steht im Protokoll, welche Stufe gebremst hat

NDI® ist eine eingetragene Marke der Vizrt NDI AB (https://ndi.video).

Flitzi Local 2.2.0 – Broadcast-Kern

- Clips, Bilder und Musik laufen in der Videomaschine (Medien-Player im Takt, mit Ton, HOLD/LOOP/NEXT in der Maschine)
- Eine Ton-Summe: SDI, Player, Mikrofone/USB/Line (WASAPI) und Abhören in der Regie
- Grafik-Ebene direkt über die Grafikkarte (geteilte Textur), Rückfall auf den bisherigen Weg
- Ablauf-Kern: Show läuft weiter, wenn die Oberfläche hängt; Wiederanlauf nach Maschinen-Absturz an der letzten Stelle
- Installer, Updates auf Knopfdruck, Zurück auf eine frühere Version; Oberfläche fest mit der App (Show-Version)
- ffmpeg mitgeliefert (Stream/Aufnahme ohne Internet-Download)
