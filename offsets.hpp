#include <Windows.h>
#include <TlHelp32.h>
#include <vector>
#include <string>
#include <sstream>
#include <iostream>

// ---------- НОВЫЕ ОФФСЕТЫ ИЗ ДАМПА (2026-03-06) ----------
namespace offsets {
    // client.dll
    constexpr DWORD dwLocalPlayerPawn = 0x2066B60;   // обновлено
    constexpr DWORD dwEntityList = 0x24AC2A8;   // обновлено
    constexpr DWORD dwViewMatrix = 0x230CFA0;   // обновлено

    // netvars (требуют проверки, если не работают — ищем новые)
    constexpr DWORD m_iHealth = 0x354;       // C_BaseEntity::m_iHealth (может устареть)
    constexpr DWORD m_iTeamNum = 0x3F3;       // C_BaseEntity::m_iTeamNum
    constexpr DWORD m_vOldOrigin = 0x1588;      // C_BasePlayerPawn::m_vOldOrigin
    constexpr DWORD m_pGameSceneNode = 0x338;       // не используется
}
// ---------------------------------------------------------

struct Vector3 { float x, y, z; };
struct Vector2 { float x, y; };

HANDLE hProcess = nullptr;
uintptr_t clientBase = 0;
HWND overlayWnd = nullptr;

DWORD GetProcessIdByName(const wchar_t* name) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W entry = { sizeof(entry) };
    DWORD pid = 0;
    if (Process32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, name) == 0) {
                pid = entry.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return pid;
}

uintptr_t GetModuleBase(DWORD pid, const wchar_t* moduleName) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    MODULEENTRY32W entry = { sizeof(entry) };
    uintptr_t base = 0;
    if (Module32FirstW(snap, &entry)) {
        do {
            if (_wcsicmp(entry.szModule, moduleName) == 0) {
                base = (uintptr_t)entry.modBaseAddr;
                break;
            }
        } while (Module32NextW(snap, &entry));
    }
    CloseHandle(snap);
    return base;
}

template <typename T>
T ReadMemory(uintptr_t address) {
    T buffer;
    ReadProcessMemory(hProcess, (LPCVOID)address, &buffer, sizeof(T), nullptr);
    return buffer;
}

bool WorldToScreen(const Vector3& world, Vector2& screen, float viewMatrix[16]) {
    float w = viewMatrix[12] * world.x + viewMatrix[13] * world.y + viewMatrix[14] * world.z + viewMatrix[15];
    if (w < 0.01f) return false;

    float invW = 1.0f / w;
    screen.x = (viewMatrix[0] * world.x + viewMatrix[1] * world.y + viewMatrix[2] * world.z + viewMatrix[3]) * invW;
    screen.y = (viewMatrix[4] * world.x + viewMatrix[5] * world.y + viewMatrix[6] * world.z + viewMatrix[7]) * invW;

    RECT rect;
    GetClientRect(overlayWnd, &rect);
    int screenWidth = rect.right - rect.left;
    int screenHeight = rect.bottom - rect.top;

    screen.x = (screen.x + 1.0f) * 0.5f * screenWidth;
    screen.y = (1.0f - screen.y) * 0.5f * screenHeight;
    return true;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_DESTROY:
        PostQuitMessage(0);
        break;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    return 0;
}

HWND CreateOverlay() {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = L"OverlayClass";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
        L"OverlayClass",
        L"CS2 ESP Overlay",
        WS_POPUP,
        0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
        nullptr, nullptr, wc.hInstance, nullptr
    );

    SetLayeredWindowAttributes(hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
    ShowWindow(hwnd, SW_SHOW);
    return hwnd;
}

DWORD WINAPI ESPThread(LPVOID) {
    AllocConsole();
    FILE* fDummy;
    freopen_s(&fDummy, "CONOUT$", "w", stdout);
    std::cout << "[ESP] Thread started, waiting for CS2..." << std::endl;

    while (true) {
        DWORD pid = GetProcessIdByName(L"cs2.exe");
        if (pid) {
            hProcess = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
            if (hProcess) {
                clientBase = GetModuleBase(pid, L"client.dll");
                if (clientBase) {
                    std::cout << "[ESP] client.dll base: 0x" << std::hex << clientBase << std::dec << std::endl;
                    break;
                }
            }
        }
        Sleep(1000);
    }

    while (true) {
        if (!hProcess || !clientBase) break;

        uintptr_t localPlayerPtr = ReadMemory<uintptr_t>(clientBase + offsets::dwLocalPlayerPawn);
        if (!localPlayerPtr) {
            Sleep(1);
            continue;
        }

        int localHealth = ReadMemory<int>(localPlayerPtr + offsets::m_iHealth);
        int localTeam = ReadMemory<int>(localPlayerPtr + offsets::m_iTeamNum);
        std::cout << "[ESP] Local player: health=" << localHealth << " team=" << localTeam << std::endl;

        float viewMatrix[16];
        if (!ReadProcessMemory(hProcess, (LPCVOID)(clientBase + offsets::dwViewMatrix), &viewMatrix, sizeof(viewMatrix), nullptr)) {
            std::cout << "[ESP] Failed to read viewMatrix" << std::endl;
        }
        else {
            std::cout << "[ESP] viewMatrix[0]=" << viewMatrix[0] << " viewMatrix[5]=" << viewMatrix[5] << std::endl;
        }

        std::vector<uintptr_t> entities;
        for (int i = 0; i < 64; i++) {
            uintptr_t entry = ReadMemory<uintptr_t>(clientBase + offsets::dwEntityList + i * 0x8);
            if (entry) {
                entities.push_back(entry);
            }
        }
        std::cout << "[ESP] Entities found: " << entities.size() << std::endl;

        HDC hdc = GetDC(overlayWnd);
        if (hdc) {
            RECT rect;
            GetClientRect(overlayWnd, &rect);
            HBRUSH blackBrush = CreateSolidBrush(RGB(0, 0, 0));
            FillRect(hdc, &rect, blackBrush);
            DeleteObject(blackBrush);

            for (uintptr_t entityPtr : entities) {
                int health = ReadMemory<int>(entityPtr + offsets::m_iHealth);
                int team = ReadMemory<int>(entityPtr + offsets::m_iTeamNum);

                if (health <= 0 || health > 100) continue;
                if (team == localTeam) continue;

                Vector3 origin = ReadMemory<Vector3>(entityPtr + offsets::m_vOldOrigin);

                Vector2 screen;
                if (WorldToScreen(origin, screen, viewMatrix)) {
                    int height = 70;
                    int width = 35;
                    RECT box = {
                        (int)screen.x - width / 2,
                        (int)screen.y - height,
                        (int)screen.x + width / 2,
                        (int)screen.y
                    };
                    FrameRect(hdc, &box, (HBRUSH)GetStockObject(WHITE_BRUSH));

                    RECT healthBar = {
                        box.left,
                        box.top - 5,
                        box.left + (int)((float)width * (health / 100.0f)),
                        box.top - 2
                    };
                    HBRUSH hGreenBrush = CreateSolidBrush(RGB(0, 255, 0));
                    FillRect(hdc, &healthBar, hGreenBrush);
                    DeleteObject(hGreenBrush);
                }
            }

            ReleaseDC(overlayWnd, hdc);
        }

        Sleep(50);
    }
    return 0;
}

int main() {
    AllocConsole();
    FILE* fDummy;
    freopen_s(&fDummy, "CONOUT$", "w", stdout);
    std::cout << "[Main] Program started" << std::endl;

    overlayWnd = CreateOverlay();
    if (!overlayWnd) {
        std::cout << "[Main] Failed to create overlay" << std::endl;
        MessageBoxA(nullptr, "Failed to create overlay", "Error", MB_OK);
        return 1;
    }
    std::cout << "[Main] Overlay created" << std::endl;

    HANDLE hThread = CreateThread(nullptr, 0, ESPThread, nullptr, 0, nullptr);

    MSG msg;
    while (GetMessage(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    CloseHandle(hThread);
    if (hProcess) CloseHandle(hProcess);
    return 0;
}