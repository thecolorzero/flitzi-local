; Flitzi Local – Installer-Ergänzung (Entscheidung 22.12. 20:45)
; Firewall-Freigaben setzt der Installer selbst (wie vMix: vMix64, vMixNDIHelper …), für Privat und Öffentlich,
; je Programmdatei mit Netzverkehr ein eindeutiger Name. Beim Deinstallieren werden sie wieder entfernt.
; Fester Installationsordner (Programme\Flitzi Local): Updates ändern den Pfad nicht, die Freigaben bleiben gültig.

!macro fzRule NAME PROG
  nsExec::Exec 'netsh advfirewall firewall delete rule name="${NAME}"'
  Pop $0
  nsExec::Exec 'netsh advfirewall firewall add rule name="${NAME}" dir=in action=allow program="${PROG}" enable=yes profile=private,public description="Flitzi Local: Handys, QR-Geräte, NDI und Steuerung im lokalen Netz"'
  Pop $0
  DetailPrint "Firewall-Freigabe ${NAME}: $0"
!macroend

; Runde 8: alte Einträge, die Windows früher beim Nachfragen selbst angelegt hat (Name = Programmdatei). Nur genau diese Namen, sonst nichts.
!macro fzRulesOld
  nsExec::Exec 'netsh advfirewall firewall delete rule name="flitzi local.exe"'
  Pop $0
  nsExec::Exec 'netsh advfirewall firewall delete rule name="flitzi-local.exe"'
  Pop $0
  nsExec::Exec 'netsh advfirewall firewall delete rule name="flitzi-engine.exe"'
  Pop $0
  DetailPrint "Alte Firewall-Einträge von früheren Versionen entfernt"
!macroend

!macro fzRulesAdd
  ; vorher beenden, sonst bleiben Dateien belegt (Maschine, Netz-Server)
  nsExec::Exec 'taskkill /F /IM flitzi-engine.exe /T'
  Pop $0
  !insertmacro fzRulesOld
  !insertmacro fzRule "Flitzi Local" "$INSTDIR\Flitzi Local.exe"
  !insertmacro fzRule "Flitzi Local Netz-Server" "$INSTDIR\resources\server\flitzi-local.exe"
  !insertmacro fzRule "Flitzi Local Videomaschine" "$INSTDIR\resources\app\engine\flitzi-engine.exe"
!macroend

!macro fzRulesDel
  nsExec::Exec 'netsh advfirewall firewall delete rule name="Flitzi Local"'
  Pop $0
  nsExec::Exec 'netsh advfirewall firewall delete rule name="Flitzi Local Netz-Server"'
  Pop $0
  nsExec::Exec 'netsh advfirewall firewall delete rule name="Flitzi Local Videomaschine"'
  Pop $0
!macroend

!macro customInstall
  !insertmacro fzRulesAdd
!macroend

!macro customUnInstall
  nsExec::Exec 'taskkill /F /IM flitzi-engine.exe /T'
  Pop $0
  !insertmacro fzRulesDel
  !insertmacro fzRulesOld
!macroend

; 2.8.6 (Runde 11): Installer machte weiter, obwohl Flitzi noch lief („Weiter“ gedrückt).
; Jetzt: Erst weiter, wenn kein Flitzi-Prozess mehr läuft. Knopf „Flitzi jetzt beenden“ (OK), sonst Abbruch.
; Ersetzt die Standard-Prüfung von electron-builder (die nur fragt, aber nicht nachprüft).
!macro customCheckAppRunning
  StrCpy $R8 0
  fzChkLoop:
    nsExec::ExecToStack `powershell -NoProfile -NonInteractive -Command "@(Get-Process -Name 'Flitzi Local','flitzi-engine','flitzi-local' -ErrorAction SilentlyContinue).Count"`
    Pop $R0
    Pop $R1
    IntOp $R2 $R1 + 0
    IntCmp $R2 0 fzChkDone fzChkDone 0
    IntOp $R8 $R8 + 1
    IntCmp $R8 4 fzChkFail 0 fzChkFail
    IfSilent fzChkKill
    IntCmp $R8 1 0 fzChkKill fzChkKill
    MessageBox MB_OKCANCEL|MB_ICONEXCLAMATION "Flitzi Local läuft noch.$\r$\n$\r$\nLäuft gerade eine Sendung? Beenden stoppt alle Ausgänge (SDI, Monitore, Stream, Aufnahme).$\r$\n$\r$\nOK = Flitzi jetzt beenden und weiter installieren$\r$\nAbbrechen = Installation abbrechen" IDOK fzChkKill
    Quit
  fzChkKill:
    DetailPrint "Flitzi wird beendet …"
    nsExec::Exec 'taskkill /F /T /IM "Flitzi Local.exe"'
    Pop $R0
    nsExec::Exec 'taskkill /F /T /IM flitzi-engine.exe'
    Pop $R0
    nsExec::Exec 'taskkill /F /T /IM flitzi-local.exe'
    Pop $R0
    Sleep 2500
    Goto fzChkLoop
  fzChkFail:
    MessageBox MB_OK|MB_ICONSTOP "Flitzi Local ließ sich nicht beenden. Bitte den Rechner neu starten und die Installation dann noch einmal starten."
    Quit
  fzChkDone:
!macroend
