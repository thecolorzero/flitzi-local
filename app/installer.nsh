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

!macro fzRulesAdd
  ; vorher beenden, sonst bleiben Dateien belegt (Maschine, Netz-Server)
  nsExec::Exec 'taskkill /F /IM flitzi-engine.exe /T'
  Pop $0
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
!macroend
