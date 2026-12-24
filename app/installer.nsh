; Flitzi Local – Installer-Ergänzung (Entscheidung 22.12. 20:45)
; Firewall-Freigaben setzt der Installer selbst (wie vMix: vMix64, vMixNDIHelper …), für Privat und Öffentlich,
; je Programmdatei mit Netzverkehr ein eindeutiger Name. Beim Deinstallieren werden sie wieder entfernt.
; Fester Installationsordner (ab 2.9.0: %LOCALAPPDATA%\Programs\Flitzi Local, vorher Programme\Flitzi Local): Updates ändern den Pfad nicht, die Freigaben bleiben gültig.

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

; 2.9.0 (24.12., Cihan): Installation je Benutzer, damit Installer und Update ohne Administratorrechte laufen (keine UAC-Abfrage mehr).
; Ordner fest: %LOCALAPPDATA%\Programs\Flitzi Local. Die Auswahl „für alle Benutzer“ gibt es nicht mehr.
!macro customInstallMode
  StrCpy $isForceCurrentInstall "1"
!macroend

; Firewall-Freigaben brauchen einmal Administratorrechte. Der Installer selbst hat keine mehr, darum:
; - Sind die Freigaben für genau diesen Ordner schon da, passiert nichts (jedes Update).
; - Fehlen sie, fragt Windows EINMAL nach (nur bei der Installation von Hand).
; - Im Update-Lauf aus der App (--updated) und im stillen Lauf wird NIE nach Rechten gefragt, auch wenn die Prüfung danebenliegt.
!macro fzRulesUser
  nsExec::Exec 'taskkill /F /IM flitzi-engine.exe /T'
  Pop $0
  nsExec::ExecToStack `powershell -NoProfile -NonInteractive -Command "$$t=(netsh advfirewall firewall show rule name='Flitzi Local Netz-Server' verbose) -join ' '; if($$t.ToLower().Contains('$INSTDIR\resources\server\flitzi-local.exe'.ToLower())){'1'}else{'0'}"`
  Pop $R0
  Pop $R1
  IntOp $R2 $R1 + 0
  IntCmp $R2 1 fzFwDone
  ${if} ${isUpdated}
    DetailPrint "Firewall-Freigaben fehlen – im Update-Lauf wird nicht nach Rechten gefragt"
    Goto fzFwDone
  ${endif}
  IfSilent fzFwDone
  InitPluginsDir
  FileOpen $R3 "$PLUGINSDIR\fzfw.ps1" w
  FileWriteUTF16LE /BOM $R3 "$$ErrorActionPreference='SilentlyContinue'$\r$\n"
  FileWriteUTF16LE $R3 "foreach($$n in 'Flitzi Local','Flitzi Local Netz-Server','Flitzi Local Videomaschine','flitzi local.exe','flitzi-local.exe','flitzi-engine.exe'){ Remove-NetFirewallRule -DisplayName $$n }$\r$\n"
  FileWriteUTF16LE $R3 "$$d='Flitzi Local: Handys, QR-Geraete, NDI und Steuerung im lokalen Netz'$\r$\n"
  FileWriteUTF16LE $R3 "New-NetFirewallRule -DisplayName 'Flitzi Local' -Direction Inbound -Action Allow -Program '$INSTDIR\Flitzi Local.exe' -Profile Private,Public -Description $$d | Out-Null$\r$\n"
  FileWriteUTF16LE $R3 "New-NetFirewallRule -DisplayName 'Flitzi Local Netz-Server' -Direction Inbound -Action Allow -Program '$INSTDIR\resources\server\flitzi-local.exe' -Profile Private,Public -Description $$d | Out-Null$\r$\n"
  FileWriteUTF16LE $R3 "New-NetFirewallRule -DisplayName 'Flitzi Local Videomaschine' -Direction Inbound -Action Allow -Program '$INSTDIR\resources\app\engine\flitzi-engine.exe' -Profile Private,Public -Description $$d | Out-Null$\r$\n"
  FileClose $R3
  DetailPrint "Firewall-Freigaben setzen (Windows fragt einmal nach) …"
  ExecShellWait "runas" "powershell.exe" '-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "$PLUGINSDIR\fzfw.ps1"' SW_HIDE
  fzFwDone:
!macroend

!macro customInstall
  !insertmacro fzRulesUser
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
