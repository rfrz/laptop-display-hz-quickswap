#include <windows.h>
#include <shellapi.h>
#include <string>
#include <vector>
#include <algorithm>

#ifndef DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED
#define DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED 11
#endif

#ifndef NIF_SHOWTIP
#define NIF_SHOWTIP 0x00000080
#endif

#define WM_TRAYICON (WM_USER + 1)
#define ID_MENU_EXIT 2003
#define ID_MENU_AUTO_SWITCH 2004
#define ID_MENU_HZ_BASE 3000 
#define IDT_DISPLAY_CHANGE_DEBOUNCE 5001

bool g_autoSwitchEnabled = false;
std::vector<DWORD> g_lastMenuRates;         

NOTIFYICONDATAW nid = {};
UINT WM_TASKBARCREATED = 0; 
HICON g_hCurrentIcon = NULL; 
bool g_currentIconOwned = false; 
const wchar_t* REG_KEY_PATH = L"Software\\RefRateApp";

// [STATE ENUMS]
enum class CloneState {
    NotCloned,
    Cloned,
    Unknown
};

enum class RefreshApplyResult {
    Failed,
    AppliedNow,
    SavedRequiresRestart
};

// [FUNGSI HELPER LOGGING]
void DebugDisplayChangeFailure(const wchar_t* action, LONG result) {
    std::wstring message = std::wstring(action) + L" failed. Result code: " + std::to_wstring(result) + L"\n";
    OutputDebugStringW(message.c_str());
}

// [FUNGSI REGISTRY]
void LoadSettings() {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY_PATH, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0;
        DWORD data = 0;
        DWORD dataSize = sizeof(data);
        
        if (RegQueryValueExW(hKey, L"AutoSwitch", NULL, &type, reinterpret_cast<LPBYTE>(&data), &dataSize) == ERROR_SUCCESS && 
            type == REG_DWORD && 
            dataSize == sizeof(DWORD)) {
            g_autoSwitchEnabled = (data != 0);
        }
        RegCloseKey(hKey);
    }
}

void SaveSettings() {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY_PATH, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD data = g_autoSwitchEnabled ? 1 : 0;
        LONG writeResult = RegSetValueExW(hKey, L"AutoSwitch", 0, REG_DWORD, (const BYTE*)&data, sizeof(data));
        
        if (writeResult != ERROR_SUCCESS) {
            OutputDebugStringW(L"Failed to persist AutoSwitch setting.\n");
        }
        RegCloseKey(hKey);
    }
}

// [FUNGSI 1] Mengambil nama internal display
std::wstring GetInternalDisplayDeviceName() {
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 numPathElements = 0, numModeElements = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPathElements, &numModeElements) != ERROR_SUCCESS) return L"";
        
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPathElements);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModeElements);
        LONG queryResult = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPathElements, paths.data(), &numModeElements, modes.data(), NULL);
        
        if (queryResult == ERROR_INSUFFICIENT_BUFFER) continue;
        if (queryResult != ERROR_SUCCESS) return L"";

        for (UINT32 i = 0; i < numPathElements; ++i) {
            DISPLAYCONFIG_TARGET_DEVICE_NAME targetName = { DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(targetName), paths[i].targetInfo.adapterId, paths[i].targetInfo.id };
            if (DisplayConfigGetDeviceInfo(&targetName.header) == ERROR_SUCCESS) {
                if (targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                    targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED) {
                    
                    DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName = { DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(sourceName), paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id };
                    if (DisplayConfigGetDeviceInfo(&sourceName.header) == ERROR_SUCCESS) {
                        return std::wstring(sourceName.viewGdiDeviceName);
                    }
                }
            }
        }
        return L"";
    }
    return L"";
}

// [FUNGSI 2] Mendapatkan daftar Refresh Rate dinamis (Filter Sentinel)
std::vector<DWORD> GetSupportedRefreshRates(const std::wstring& deviceName) {
    std::vector<DWORD> rates;
    DEVMODEW current = {};
    current.dmSize = sizeof(current);

    if (!EnumDisplaySettingsW(deviceName.c_str(), ENUM_CURRENT_SETTINGS, &current)) return rates;

    for (DWORD i = 0;; ++i) {
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);

        if (!EnumDisplaySettingsW(deviceName.c_str(), i, &mode)) break; 

        bool sameResolution = 
            (mode.dmPelsWidth == current.dmPelsWidth) &&
            (mode.dmPelsHeight == current.dmPelsHeight) &&
            (mode.dmBitsPerPel == current.dmBitsPerPel);

        if (sameResolution && mode.dmDisplayFrequency > 1) {
            if (std::find(rates.begin(), rates.end(), mode.dmDisplayFrequency) == rates.end()) {
                rates.push_back(mode.dmDisplayFrequency);
            }
        }
    }
    std::sort(rates.begin(), rates.end()); 
    return rates;
}

// [FUNGSI GDI] Menggambar Icon Angka
HICON CreateHzIcon(DWORD hz) {
    int cx = GetSystemMetrics(SM_CXSMICON);
    int cy = GetSystemMetrics(SM_CYSMICON);

    HDC hdcScreen = GetDC(NULL);
    if (!hdcScreen) return NULL;

    HDC hDCColor = CreateCompatibleDC(hdcScreen);
    HDC hDCMask = CreateCompatibleDC(hdcScreen);
    HBITMAP hbmColor = CreateCompatibleBitmap(hdcScreen, cx, cy);
    HBITMAP hbmMask = CreateBitmap(cx, cy, 1, 1, NULL); 

    if (!hDCColor || !hDCMask || !hbmColor || !hbmMask) {
        if (hbmColor) DeleteObject(hbmColor);
        if (hbmMask) DeleteObject(hbmMask);
        if (hDCColor) DeleteDC(hDCColor);
        if (hDCMask) DeleteDC(hDCMask);
        ReleaseDC(NULL, hdcScreen);
        return NULL;
    }

    HBITMAP hOldColor = (HBITMAP)SelectObject(hDCColor, hbmColor);
    HBITMAP hOldMask = (HBITMAP)SelectObject(hDCMask, hbmMask);

    RECT rc = { 0, 0, cx, cy };

    HBRUSH hWhiteBrush = (HBRUSH)GetStockObject(WHITE_BRUSH);
    FillRect(hDCMask, &rc, hWhiteBrush); 
    
    HBRUSH hBlackBrush = (HBRUSH)GetStockObject(BLACK_BRUSH);
    SelectObject(hDCMask, hBlackBrush);
    SelectObject(hDCMask, GetStockObject(NULL_PEN));
    RoundRect(hDCMask, 0, 0, cx, cy, cx / 4, cy / 4); 

    FillRect(hDCColor, &rc, hBlackBrush);
    
    HBRUSH hBgBrush = CreateSolidBrush(RGB(40, 40, 40));
    if (hBgBrush) {
        HBRUSH hOldBrush = (HBRUSH)SelectObject(hDCColor, hBgBrush);
        HPEN hOldPen = (HPEN)SelectObject(hDCColor, GetStockObject(NULL_PEN));

        RoundRect(hDCColor, 0, 0, cx, cy, cx / 4, cy / 4);
        
        SelectObject(hDCColor, hOldPen);
        SelectObject(hDCColor, hOldBrush);
        DeleteObject(hBgBrush);
    }

    SetTextColor(hDCColor, RGB(255, 255, 255));
    SetBkMode(hDCColor, TRANSPARENT);

    std::wstring text = std::to_wstring(hz);
    int fontSize = (text.length() >= 3) ? (cy * 55 / 100) : (cy * 75 / 100);
    HFONT hFont = CreateFontW(fontSize, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Arial");
    
    HFONT hOldFont = NULL;
    if (hFont) {
        hOldFont = (HFONT)SelectObject(hDCColor, hFont);
    }

    DrawTextW(hDCColor, text.c_str(), -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if (hOldFont) SelectObject(hDCColor, hOldFont);
    if (hFont) DeleteObject(hFont);

    SelectObject(hDCColor, hOldColor);
    SelectObject(hDCMask, hOldMask);
    DeleteDC(hDCColor);
    DeleteDC(hDCMask);
    ReleaseDC(NULL, hdcScreen);

    ICONINFO ii = { 0 };
    ii.fIcon = TRUE;
    ii.hbmColor = hbmColor;
    ii.hbmMask = hbmMask;
    HICON hIcon = CreateIconIndirect(&ii);

    DeleteObject(hbmColor);
    DeleteObject(hbmMask);

    return hIcon;
}

// [FUNGSI UI] Membaca Hz aktual dan mengupdate Icon Tray
void UpdateTrayIcon() {
    std::wstring internalDisplay = GetInternalDisplayDeviceName();
    
    bool internalDisplayActive = !internalDisplay.empty();
    bool hasExplicitHz = false;
    bool usesHardwareDefault = false;
    bool currentModeUnavailable = false;
    DWORD currentHz = 0;
    
    if (internalDisplayActive) {
        DEVMODEW dm = {};
        dm.dmSize = sizeof(DEVMODEW);
        if (EnumDisplaySettingsW(internalDisplay.c_str(), ENUM_CURRENT_SETTINGS, &dm)) {
            if (dm.dmDisplayFrequency > 1) {
                currentHz = dm.dmDisplayFrequency;
                hasExplicitHz = true;
            } else {
                usesHardwareDefault = true;
            }
        } else {
            currentModeUnavailable = true;
        }
    }
    
    HICON hNewIcon = NULL;
    bool isOwned = false;

    if (hasExplicitHz) {
        hNewIcon = CreateHzIcon(currentHz);
        if (hNewIcon) {
            isOwned = true;
        }
        std::wstring tip = L"Refresh Rate: " + std::to_wstring(currentHz) + L" Hz";
        wcscpy_s(nid.szTip, tip.c_str());
    } 

    // UX Fix: Proteksi Hierarki Tooltip jika pembuatan Icon GDI gagal
    if (!hNewIcon) {
        hNewIcon = LoadIconW(NULL, IDI_APPLICATION);
        isOwned = false;
        
        if (hasExplicitHz) {
            std::wstring tip = L"Refresh Rate: " + std::to_wstring(currentHz) + L" Hz";
            wcscpy_s(nid.szTip, tip.c_str());
        } else if (usesHardwareDefault) {
            wcscpy_s(nid.szTip, L"Refresh Rate: Hardware Default");
        } else if (currentModeUnavailable) {
            wcscpy_s(nid.szTip, L"Refresh Rate: Unavailable");
        } else {
            wcscpy_s(nid.szTip, L"Refresh Rate Changer (Inactive)");
        }
    }
    
    nid.hIcon = hNewIcon;
    
    if (!Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            Shell_NotifyIconW(NIM_SETVERSION, &nid);
        } else {
            OutputDebugStringW(L"Failed to restore tray icon.\n");
        }
    }
    
    if (g_currentIconOwned && g_hCurrentIcon) {
        DestroyIcon(g_hCurrentIcon);
    }
    
    g_hCurrentIcon = hNewIcon;
    g_currentIconOwned = isOwned;
}

// [FUNGSI 3] Eksekutor Perubahan
RefreshApplyResult SetRefreshRate(const std::wstring& deviceName, DWORD targetHz, bool persistDisplayMode, bool isSilent = false) {
    if (deviceName.empty()) return RefreshApplyResult::Failed;

    DEVMODEW dm = {};
    dm.dmSize = sizeof(DEVMODEW);
    if (!EnumDisplaySettingsW(deviceName.c_str(), ENUM_CURRENT_SETTINGS, &dm)) return RefreshApplyResult::Failed;

    dm.dmDisplayFrequency = targetHz;
    dm.dmFields = DM_DISPLAYFREQUENCY;

    LONG testResult = ChangeDisplaySettingsExW(deviceName.c_str(), &dm, NULL, CDS_TEST, NULL);
    if (testResult != DISP_CHANGE_SUCCESSFUL) {
        if (!isSilent) MessageBoxW(NULL, L"Refresh rate tidak didukung oleh resolusi saat ini.", L"Error", MB_ICONERROR);
        return RefreshApplyResult::Failed;
    }

    DWORD flags = persistDisplayMode ? CDS_UPDATEREGISTRY : 0;
    LONG applyResult = ChangeDisplaySettingsExW(deviceName.c_str(), &dm, NULL, flags, NULL);
    
    if (applyResult == DISP_CHANGE_SUCCESSFUL) {
        return RefreshApplyResult::AppliedNow;
    }

    if (persistDisplayMode && applyResult == DISP_CHANGE_RESTART) {
        if (!isSilent) {
            MessageBoxW(NULL, L"Refresh rate telah disimpan dan akan diterapkan setelah restart.", L"Refresh Rate Changer", MB_ICONINFORMATION);
        }
        return RefreshApplyResult::SavedRequiresRestart;
    }

    if (!isSilent) MessageBoxW(NULL, L"Gagal menerapkan refresh rate.", L"Error", MB_ICONERROR);
    return RefreshApplyResult::Failed; 
}

// Helper: Memeriksa apakah Mode Display Persisten di OS sudah sama dengan target
bool IsPersistedDisplayModeTarget(const std::wstring& deviceName, const DEVMODEW& currentMode, DWORD targetHz) {
    DEVMODEW persisted = {};
    persisted.dmSize = sizeof(DEVMODEW);

    if (!EnumDisplaySettingsW(deviceName.c_str(), ENUM_REGISTRY_SETTINGS, &persisted)) {
        return false;
    }

    return (persisted.dmDisplayFrequency == targetHz &&
            persisted.dmPelsWidth == currentMode.dmPelsWidth &&
            persisted.dmPelsHeight == currentMode.dmPelsHeight &&
            persisted.dmBitsPerPel == currentMode.dmBitsPerPel);
}

// Helper: Menyimpan setting ke registry tanpa mengubah status layar aktif (NORESET)
LONG PersistCurrentDisplayModeWithoutReset(const std::wstring& deviceName, DEVMODEW mode, DWORD targetHz) {
    mode.dmDisplayFrequency = targetHz;
    mode.dmFields = DM_DISPLAYFREQUENCY | DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;

    return ChangeDisplaySettingsExW(deviceName.c_str(), &mode, NULL, CDS_UPDATEREGISTRY | CDS_NORESET, NULL);
}

// LUID Helper (Hybrid GPU Safe)
bool SameLuid(const LUID& a, const LUID& b) {
    return a.HighPart == b.HighPart && a.LowPart == b.LowPart;
}

// [FUNGSI BARU] Internal Panel Clone Detection (Abaikan Clone Antar Monitor Eksternal)
CloneState GetInternalPanelCloneState() {
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 numPathElements = 0, numModeElements = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &numPathElements, &numModeElements) != ERROR_SUCCESS) {
            return CloneState::Unknown;
        }

        std::vector<DISPLAYCONFIG_PATH_INFO> paths(numPathElements);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(numModeElements);
        
        LONG queryResult = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &numPathElements, paths.data(), &numModeElements, modes.data(), nullptr);
        
        if (queryResult == ERROR_INSUFFICIENT_BUFFER) continue;
        if (queryResult != ERROR_SUCCESS) return CloneState::Unknown;

        for (UINT32 i = 0; i < numPathElements; ++i) {
            DISPLAYCONFIG_TARGET_DEVICE_NAME targetName = { DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(targetName), paths[i].targetInfo.adapterId, paths[i].targetInfo.id };
            if (DisplayConfigGetDeviceInfo(&targetName.header) != ERROR_SUCCESS) continue;

            bool isInternal = (targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
                               targetName.outputTechnology == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED);

            if (!isInternal) continue;

            for (UINT32 j = 0; j < numPathElements; ++j) {
                if (i == j) continue;

                bool sharesInternalSource = SameLuid(paths[i].sourceInfo.adapterId, paths[j].sourceInfo.adapterId) &&
                                            paths[i].sourceInfo.id == paths[j].sourceInfo.id;

                if (sharesInternalSource) {
                    return CloneState::Cloned;
                }
            }
            return CloneState::NotCloned;
        }
        return CloneState::Unknown;
    }
    return CloneState::Unknown;
}

// [FUNGSI 5] Menerapkan Refresh Rate berdasarkan Power State
void ApplyAutoRefreshRate() {
    if (!g_autoSwitchEnabled) return; 

    CloneState cloneState = GetInternalPanelCloneState();
    if (cloneState == CloneState::Cloned || cloneState == CloneState::Unknown) return;

    std::wstring internalDisplay = GetInternalDisplayDeviceName();
    if (internalDisplay.empty()) return;

    std::vector<DWORD> rates = GetSupportedRefreshRates(internalDisplay);
    if (rates.empty()) return;

    SYSTEM_POWER_STATUS sps;
    if (GetSystemPowerStatus(&sps)) {
        if (sps.ACLineStatus == 255) return; 

        bool isPluggedIn = (sps.ACLineStatus == 1);
        DWORD targetHz = isPluggedIn ? rates.back() : rates.front();

        DEVMODEW current = {};
        current.dmSize = sizeof(DEVMODEW);
        if (!EnumDisplaySettingsW(internalDisplay.c_str(), ENUM_CURRENT_SETTINGS, &current)) {
            return;
        }

        bool activeAlreadyTarget = (current.dmDisplayFrequency == targetHz);
        bool persistedAlreadyTarget = IsPersistedDisplayModeTarget(internalDisplay, current, targetHz);

        if (activeAlreadyTarget && persistedAlreadyTarget) {
            return;
        }

        if (activeAlreadyTarget && !persistedAlreadyTarget) {
            LONG persistResult = PersistCurrentDisplayModeWithoutReset(internalDisplay, current, targetHz);
            if (persistResult != DISP_CHANGE_SUCCESSFUL && persistResult != DISP_CHANGE_RESTART) {
                DebugDisplayChangeFailure(L"Persist without reset", persistResult);
            }
            return;
        }

        RefreshApplyResult result = SetRefreshRate(internalDisplay, targetHz, true, true);
        if (result == RefreshApplyResult::AppliedNow) {
            UpdateTrayIcon(); 
        } else if (result == RefreshApplyResult::Failed) {
            OutputDebugStringW(L"Automatic refresh-rate apply failed.\n");
        }
    }
}

// [FUNGSI 4] Logika UI dan System Tray
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_TASKBARCREATED) {
        if (Shell_NotifyIconW(NIM_ADD, &nid)) {
            Shell_NotifyIconW(NIM_SETVERSION, &nid); 
            UpdateTrayIcon(); 
        }
        return 0;
    }

    switch (msg) {
        case WM_POWERBROADCAST:
            if (wParam == PBT_APMPOWERSTATUSCHANGE) ApplyAutoRefreshRate();
            break;

        case WM_DISPLAYCHANGE:
            SetTimer(hwnd, IDT_DISPLAY_CHANGE_DEBOUNCE, 1500, NULL);
            break;

        case WM_TIMER:
            if (wParam == IDT_DISPLAY_CHANGE_DEBOUNCE) {
                KillTimer(hwnd, IDT_DISPLAY_CHANGE_DEBOUNCE);
                ApplyAutoRefreshRate(); 
                UpdateTrayIcon(); 
            }
            break;

        case WM_TRAYICON:
            if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_LBUTTONUP || LOWORD(lParam) == WM_CONTEXTMENU) {
                POINT curPoint;
                GetCursorPos(&curPoint);

                HMENU hMenu = CreatePopupMenu();
                std::wstring currentInternalDisplay = GetInternalDisplayDeviceName();
                g_lastMenuRates.clear(); 

                CloneState cloneState = GetInternalPanelCloneState();

                if (cloneState == CloneState::Cloned) {
                    InsertMenuW(hMenu, 0, MF_BYPOSITION | MF_STRING | MF_DISABLED | MF_GRAYED, 0, L"Duplicate Mode Active (App Paused)");
                } 
                else if (cloneState == CloneState::Unknown) {
                    InsertMenuW(hMenu, 0, MF_BYPOSITION | MF_STRING | MF_DISABLED | MF_GRAYED, 0, L"Display Status Unavailable (App Paused)");
                }
                else if (currentInternalDisplay.empty()) {
                    InsertMenuW(hMenu, 0, MF_BYPOSITION | MF_STRING | MF_DISABLED | MF_GRAYED, 0, L"Internal Display: Inactive");
                } 
                else {
                    DEVMODEW dm = {};
                    dm.dmSize = sizeof(DEVMODEW);
                    DWORD currentHz = 0;
                    if (EnumDisplaySettingsW(currentInternalDisplay.c_str(), ENUM_CURRENT_SETTINGS, &dm)) {
                        currentHz = dm.dmDisplayFrequency;
                    }

                    g_lastMenuRates = GetSupportedRefreshRates(currentInternalDisplay);
                    for (size_t i = 0; i < g_lastMenuRates.size(); ++i) {
                        UINT flag = (g_lastMenuRates[i] == currentHz) ? (MF_STRING | MF_CHECKED) : (MF_STRING | MF_UNCHECKED);
                        std::wstring menuText = std::to_wstring(g_lastMenuRates[i]) + L" Hz";
                        InsertMenuW(hMenu, (UINT)i, MF_BYPOSITION | flag, ID_MENU_HZ_BASE + (UINT)i, menuText.c_str());
                    }
                }

                InsertMenuW(hMenu, -1, MF_SEPARATOR, 0, NULL);
                
                UINT autoSwitchFlag = g_autoSwitchEnabled ? (MF_STRING | MF_CHECKED) : (MF_STRING | MF_UNCHECKED);
                std::wstring autoMenuText = L"Auto Switch (Low Hz on Battery)";
                
                if (cloneState == CloneState::Cloned && g_autoSwitchEnabled) {
                    autoMenuText = L"Auto Switch [Paused in Duplicate]";
                } else if (cloneState == CloneState::Unknown && g_autoSwitchEnabled) {
                    autoMenuText = L"Auto Switch [Paused: Display State Unknown]";
                } else if (g_autoSwitchEnabled && currentInternalDisplay.empty()) {
                    autoMenuText = L"Auto Switch [Waiting for Internal Panel]";
                }
                
                InsertMenuW(hMenu, -1, MF_BYPOSITION | autoSwitchFlag, ID_MENU_AUTO_SWITCH, autoMenuText.c_str());
                InsertMenuW(hMenu, -1, MF_SEPARATOR, 0, NULL);
                InsertMenuW(hMenu, -1, MF_BYPOSITION | MF_STRING, ID_MENU_EXIT, L"Exit");

                SetForegroundWindow(hwnd);
                TrackPopupMenu(hMenu, TPM_BOTTOMALIGN | TPM_LEFTALIGN, curPoint.x, curPoint.y, 0, hwnd, NULL);
                PostMessageW(hwnd, WM_NULL, 0, 0); 
                DestroyMenu(hMenu); 
            }
            break;

        case WM_COMMAND: {
            WORD menuID = LOWORD(wParam);
            
            if (menuID >= ID_MENU_HZ_BASE && menuID < ID_MENU_HZ_BASE + 1000) {
                size_t index = menuID - ID_MENU_HZ_BASE; 
                
                if (index < g_lastMenuRates.size()) {
                    CloneState cloneState = GetInternalPanelCloneState();
                    if (cloneState != CloneState::NotCloned) {
                        MessageBoxW(hwnd, L"Perintah dibatalkan karena Duplicate Mode sedang aktif atau status display belum stabil.", L"Refresh Rate Changer", MB_ICONINFORMATION);
                        break;
                    }

                    DWORD targetHz = g_lastMenuRates[index]; 
                    
                    std::wstring safeInternalDisplay = GetInternalDisplayDeviceName();
                    if (safeInternalDisplay.empty()) {
                        MessageBoxW(hwnd, L"Perintah dibatalkan. Internal display sedang tidak aktif.", L"Refresh Rate Changer", MB_ICONINFORMATION);
                    } else {
                        RefreshApplyResult result = SetRefreshRate(safeInternalDisplay, targetHz, true, false);
                        
                        if (result != RefreshApplyResult::Failed) {
                            if (g_autoSwitchEnabled) {
                                g_autoSwitchEnabled = false;
                                SaveSettings();
                            }
                            if (result == RefreshApplyResult::AppliedNow) {
                                UpdateTrayIcon();
                            }
                        }
                    }
                }
            } 
            else if (menuID == ID_MENU_AUTO_SWITCH) {
                g_autoSwitchEnabled = !g_autoSwitchEnabled; 
                SaveSettings(); 
                if (g_autoSwitchEnabled) {
                    ApplyAutoRefreshRate();
                }
            }
            else if (menuID == ID_MENU_EXIT) {
                DestroyWindow(hwnd);
            }
            break;
        }

        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE, &nid);
            if (g_currentIconOwned && g_hCurrentIcon) {
                DestroyIcon(g_hCurrentIcon);
                g_hCurrentIcon = NULL;
                g_currentIconOwned = false;
            }
            PostQuitMessage(0);
            break;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, PWSTR lpCmdLine, int nCmdShow) {
    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"Local\\RefRateApp_SingleInstance");
    if (!hMutex) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(hMutex);
        return 0; 
    }

    LoadSettings();

    WM_TASKBARCREATED = RegisterWindowMessageW(L"TaskbarCreated");
    if (WM_TASKBARCREATED == 0) {
        CloseHandle(hMutex);
        return 1;
    }

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = L"RefRateApp";
    if (!RegisterClassW(&wc)) {
        CloseHandle(hMutex);
        return 1; 
    }

    HWND hwnd = CreateWindowExW(0, L"RefRateApp", L"RefRate", 0, 0, 0, 0, 0, nullptr, nullptr, hInstance, nullptr);
    if (!hwnd) {
        CloseHandle(hMutex);
        return 1;
    }

    nid.cbSize = sizeof(NOTIFYICONDATAW);
    nid.hWnd = hwnd;
    nid.uID = 1001;
    nid.uVersion = NOTIFYICON_VERSION_4; 
    // UX Fix: Memastikan Tooltip tidak tertahan oleh NIF_SHOWTIP
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon = LoadIconW(NULL, IDI_APPLICATION); 
    wcscpy_s(nid.szTip, L"Refresh Rate Changer");

    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        CloseHandle(hMutex);
        return 1;
    }
    Shell_NotifyIconW(NIM_SETVERSION, &nid); 

    ApplyAutoRefreshRate();
    UpdateTrayIcon(); 

    MSG msg;
    BOOL bRet;
    while ((bRet = GetMessageW(&msg, NULL, 0, 0)) != 0) {
        if (bRet == -1) break; 
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    
    CloseHandle(hMutex);
    return 0;
}