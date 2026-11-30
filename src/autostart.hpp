#pragma once

// "Start with Windows" via HKCU\Software\Microsoft\Windows\CurrentVersion\Run (no admin rights needed).
bool IsAutostartEnabled();
bool SetAutostartEnabled(bool enable);
