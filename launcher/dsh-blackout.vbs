' dsh-blackout.vbs - hidden launcher for dsh-blackout.exe (600s real-idle threshold)
Dim sh, fso, here, exe
Set sh = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")
here = fso.GetParentFolderName(WScript.ScriptFullName)
exe = here & "\dsh-blackout.exe"
If Not fso.FileExists(exe) Then WScript.Quit 1
sh.Run """" & exe & """ -IdleSeconds 600", 0, False

