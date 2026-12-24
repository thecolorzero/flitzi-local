Flitzi Local 2.9.0 – Update im Programm ohne Rechte-Abfrage (Test-Build, kein Release)

- Installation je Benutzer (Ordner %LOCALAPPDATA%\Programs\Flitzi Local): Installer und Update brauchen keine Administratorrechte mehr
- Firewall-Freigaben: Windows fragt nur bei der ersten Installation einmal nach, bei Updates nicht mehr
- Test-Builds holen ihr Update aus dem Test-Kanal, nicht aus den öffentlichen Releases
- Update aus dem Programm läuft still: App schließt, installiert, startet neu
- Umstieg von einer älteren Version: alte Version einmal von Hand deinstallieren, dann 2.9.0 installieren

Flitzi Local 2.7.1 – Regie Entwurf 15 und Korrekturen aus dem Hallentest

- Neue Regie (Entwurf 15) jetzt fest in der App: Ausgänge „erst wohin, dann was“, DSK 1/2, Übergänge, Moderator- und Team-Tablets (Gästebetreuung, Backstage, Kunde), Plan/Ist, Moderationskarten
- Ausgang hinzufügen: SDI-Ausgänge stehen auch da, wenn die Videomaschine noch aus ist – sie startet bei der Auswahl. Ein SDI mit Kamera-Eingang wird markiert
- SDI verliert Bilder: Warnung direkt in der Ausgangszeile mit „In-to-Out-Latenz +1“. Dazu ein Diagnose-Eintrag im Protokoll
- Regie neu laden: Programm, Vorschau, Programmpunkt und Ausgabe-Fenster bleiben
- Publikum/Handys: der lokale Server reicht alle Event-Adressen durch; fehlt das Event, fragt die Regie nicht mehr jede Sekunde

Flitzi Local 2.7.0 – Maschine auf Broadcast-Niveau

Neue Regie (Live · Interaktiv · Ton · Bearbeiten)
- Neue Oberfläche: Arbeitsbereiche unten (F1–F4), Kopf mit Suchen (Strg+K), Show-Check, Redezeit, Moderation, Fragen und ON-AIR-Anzeige
- Live: „Bild“ (Kameras, Folien, PiPs) und „Einblendungen“ mit TAKE/OUT, Interaktiv in 4 Schritten (Frage, Abstimmen, Ergebnis, Raus)
- PiP-Layouts in der Maschine: bis zu 8 Fenster mit runden Ecken, Rahmen, Ausschnitt ohne Verzerren und Morph-Übergang
- Weitere Stage-Ausgänge mit eigener Ansicht (Programm + Redezeit, Folien + Redezeit …)
- 3D-Vorlage „Liegende Riesen-Typo“: Schrift liegt auf dem Boden, Kamera gleitet vorbei

Sendung zuerst
- Die Sendung hat bei der Grafikkarte die höchste Priorität (Echtzeit, wenn Windows es erlaubt). Laden, Aufräumen und Rendern warten nie mehr im Bildtakt
- SDI-Ausgänge ohne zweite Kopie: Die DeckLink-Karte holt das fertige Bild direkt ab, fertige Bilder gehen bis zu ein Bild früher raus
- In-to-Out-Latenz der SDI-Ausgänge einstellbar (wie Aximmetry), mit „Latenz automatisch ermitteln“. Wird sie nicht gehalten, kommt eine Meldung mit Lösung (⚙ Einstellungen → Hardware)
- Renderzeit wie bei vMix unten in der Statusleiste („Render 6,2 / 20 ms“)
- Show-Check beim Wechsel auf Live/Show: fehlende Dateien, Renderzeit, SDI-Latenz
- Lief die Maschine beim Beenden, startet sie beim nächsten App-Start wieder (Format, Eingänge, Monitor- und SDI-Ausgänge, LUTs, Programm)

3D-Szene (vorher „3D-Kulisse“)
- Neue Namen: 3D-Szene mit „Hintergrund“ und „Logo-Animation“, „Rendern“, „Live einsetzen“
- Rendern nur in der Vorbereitung. Der Eintrag steht sofort mit Standbild und Fortschritt im Ablauf, mehrere Aufträge kommen in eine Warteschlange. Beim Schalten auf Live: Rückfrage, Abbrechen löscht alles sauber
- Rendern mit drei Puffern im Wechsel auf eigener Warteschlange
- Leuchten (Bloom) und Tiefenschärfe; alte Szene-Dateien werden aufgeräumt; Abspielkopf springt nicht mehr; Textur-Größe „grob“ macht Muster größer
- Live-Einsätze liegen als Ebene über dem Programm (durchsichtiger Hintergrund)

Bild und Farbe
- Kamera direkt in der Maschine (SDI-Ton, Soundcheck, Delay)
- Skalieren in Sendequalität, 1080i bewegungsadaptiv aufgelöst, LUTs (.cube) je Eingang und Programm, 16 Bit Gleitkomma wählbar
- Shader-Speicher auf der lokalen SSD (%LOCALAPPDATA%\Flitzi Local\Shader), Encoder wahlweise auf zweiter NVIDIA-Karte

Events
- Publikumspreis: Stimme ändern, solange die Abstimmung läuft; jede Stimme und Änderung im Stimmen-Protokoll; „✓ Stimme gezählt“
- Regie: Verbindung getrennt/wieder da je eine Meldung, Grafiken behalten den letzten Stand; „Ergebnis vor der Auflösung prüfen“ als Schalter

Exporte
- ProRes in der App über ffmpeg der App (keine 2-GB-Grenze), im Browser vorab geprüft mit Hinweis
- Show-Looks: lange Opener-Titel bei Neon/Bildbox brechen um, Gala Gold passt im Hochformat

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
