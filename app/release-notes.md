Flitzi Local 2.3.0 – Mischpult, NDI, Feed-Mapping

- Mischpult in der Maschine: Kanalzug je Quelle (Trittschall, Noise Gate, Rauschminderung klassisch oder KI/RNNoise, De-Esser, EQ, Kompressor, Stimm-Effekte, Limiter), jede Funktion mit Erklärung und Verzögerung
- Subgruppen 1–4, Aux 1–4 mit Sends vor/nach Fader, N-1 für Videocalls, Ducking (Hart/Mittel/Weich), Aux auf eigene ASIO-Ausgänge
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
