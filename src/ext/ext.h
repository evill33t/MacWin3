// Built-in DLLs other than KERNEL/USER/GDI. Each registerXxx lives in src/ext/<name>.cpp(.mm).
#pragma once
namespace ext {
void registerKeyboard();   // KEYBOARD.DRV exports (AnsiToOem, VkKeyScan, MapVirtualKey, ToAscii ...)
void registerSystem();     // SYSTEM.DRV, MOUSE.DRV
void registerSound();      // SOUND.DRV
void registerComm();       // COMM.DRV (USER's comm API is in src/user/comm part of ext/comm.cpp)
void registerToolhelp();
void registerLzexpand();
void registerVer();
void registerWin87em();
void registerShell();
void registerCommdlg();
void registerDdeml();
void registerOle();        // OLECLI + OLESVR
void registerMmsystem();
void registerAll();
}
