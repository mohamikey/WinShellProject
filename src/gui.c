#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ID_COMMAND 101
#define ID_RUN 102
#define ID_OUTPUT 103
#define ID_CLEAR 104
#define ID_THEME 105
#define ID_HISTORY 106
#define HISTORY_SIZE 100
#define WM_SHELL_OUTPUT (WM_APP + 10)
#define WM_SHELL_CLOSED (WM_APP + 11)

static HWND hCommand, hOutput, hStatus, hHistory;
static char shellPath[MAX_PATH];
static char history[HISTORY_SIZE][4096];
static int historyCount = 0;
static int darkMode = 1;
static HBRUSH hBackground = NULL, hPanel = NULL;
static COLORREF bgColor, panelColor, textColor, inputColor;
static WNDPROC oldCommandProc = NULL;
static HANDLE hShellInput = NULL, hShellOutput = NULL, hShellProcess = NULL, hShellThread = NULL;
static HWND hMainWindow = NULL;
static DWORD WINAPI output_reader_thread(LPVOID unused);
static int start_shell_server(void);
static void stop_shell_server(void);

static void set_theme(void) {
    bgColor = darkMode ? RGB(24, 27, 33) : RGB(245, 247, 250);
    panelColor = darkMode ? RGB(34, 39, 48) : RGB(255, 255, 255);
    textColor = darkMode ? RGB(232, 236, 242) : RGB(35, 40, 48);
    inputColor = darkMode ? RGB(19, 22, 28) : RGB(255, 255, 255);
    if (hBackground) DeleteObject(hBackground);
    if (hPanel) DeleteObject(hPanel);
    hBackground = CreateSolidBrush(bgColor);
    hPanel = CreateSolidBrush(panelColor);
}

static void append_text(const char *s) {
    int n = GetWindowTextLengthA(hOutput);
    SendMessageA(hOutput, EM_SETSEL, (WPARAM)n, (LPARAM)n);
    SendMessageA(hOutput, EM_REPLACESEL, FALSE, (LPARAM)s);
    SendMessageA(hOutput, EM_SCROLLCARET, 0, 0);
}

static void add_history(const char *command) {
    if (!command || !*command) return;
    if (historyCount && strcmp(history[historyCount - 1], command) == 0) return;
    if (historyCount < HISTORY_SIZE) {
        strncpy(history[historyCount], command, sizeof(history[0]) - 1);
        history[historyCount][sizeof(history[0]) - 1] = 0;
        historyCount++;
    } else {
        memmove(history, history + 1, sizeof(history[0]) * (HISTORY_SIZE - 1));
        strncpy(history[HISTORY_SIZE - 1], command, sizeof(history[0]) - 1);
        history[HISTORY_SIZE - 1][sizeof(history[0]) - 1] = 0;
    }
    SendMessageA(hHistory, CB_ADDSTRING, 0, (LPARAM)command);
}

/* Quote one Windows command-line argument using the Windows CRT rules. */
static void append_quoted(char *out, size_t cap, const char *arg) {
    size_t used = strlen(out);
    if (used + 2 >= cap) return;
    out[used++] = '"'; out[used] = 0;
    size_t slashes = 0;
    for (const char *p = arg; *p && used + 3 < cap; ++p) {
        if (*p == '\\') { slashes++; continue; }
        if (*p == '"') {
            while (slashes > 0 && used + 2 < cap) { out[used++]='\\'; out[used++]='\\'; slashes--; }
            slashes = 0;
            if (used + 2 < cap) out[used++]='\\';
            if (used + 1 < cap) out[used++]='"';
        } else {
            while (slashes > 0 && used + 1 < cap) { out[used++]='\\'; slashes--; }
            slashes = 0;
            if (used + 1 < cap) out[used++]=*p;
        }
    }
    while (slashes > 0 && used + 2 < cap) { out[used++]='\\'; out[used++]='\\'; slashes--; }
    if (used + 1 < cap) out[used++]='"';
    out[used] = 0;
}

static int start_shell_server(void) {
    if (hShellProcess && WaitForSingleObject(hShellProcess, 0) == WAIT_TIMEOUT) return 1;
    if (hShellProcess || hShellInput || hShellOutput || hShellThread) stop_shell_server();
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE childInRead = NULL, parentInWrite = NULL, parentOutRead = NULL, childOutWrite = NULL;
    if (!CreatePipe(&childInRead, &parentInWrite, &sa, 0)) return 0;
    if (!CreatePipe(&parentOutRead, &childOutWrite, &sa, 0)) {
        CloseHandle(childInRead); CloseHandle(parentInWrite); return 0;
    }
    SetHandleInformation(parentInWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(parentOutRead, HANDLE_FLAG_INHERIT, 0);
    char cmdline[MAX_PATH + 32] = "\"";
    strncat(cmdline, shellPath, sizeof(cmdline)-strlen(cmdline)-1);
    strncat(cmdline, "\" --server", sizeof(cmdline)-strlen(cmdline)-1);
    STARTUPINFOA si; PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si)); ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = childInRead; si.hStdOutput = childOutWrite; si.hStdError = childOutWrite;
    BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(childInRead); CloseHandle(childOutWrite);
    if (!ok) { CloseHandle(parentInWrite); CloseHandle(parentOutRead); return 0; }
    hShellInput = parentInWrite; hShellOutput = parentOutRead; hShellProcess = pi.hProcess;
    CloseHandle(pi.hThread);
    hShellThread = CreateThread(NULL, 0, output_reader_thread, NULL, 0, NULL);
    if (!hShellThread) { stop_shell_server(); return 0; }
    return 1;
}

static DWORD WINAPI output_reader_thread(LPVOID unused) {
    (void)unused;
    char buffer[2048]; DWORD got;
    while (hShellOutput && ReadFile(hShellOutput, buffer, sizeof(buffer)-1, &got, NULL) && got) {
        char *copy = (char*)malloc(got + 1);
        if (!copy) continue;
        memcpy(copy, buffer, got); copy[got] = 0;
        if (!PostMessageA(hMainWindow, WM_SHELL_OUTPUT, 0, (LPARAM)copy)) free(copy);
    }
    PostMessageA(hMainWindow, WM_SHELL_CLOSED, 0, 0);
    return 0;
}

static void stop_shell_server(void) {
    if (hShellInput) {
        const char *bye = "__WINSHELL_SHUTDOWN__\n"; DWORD written;
        WriteFile(hShellInput, bye, (DWORD)strlen(bye), &written, NULL);
        CloseHandle(hShellInput); hShellInput = NULL;
    }
    if (hShellProcess) {
        if (WaitForSingleObject(hShellProcess, 1500) == WAIT_TIMEOUT) TerminateProcess(hShellProcess, 0);
        CloseHandle(hShellProcess); hShellProcess = NULL;
    }
    if (hShellThread) { WaitForSingleObject(hShellThread, 1000); CloseHandle(hShellThread); hShellThread = NULL; }
    if (hShellOutput) { CloseHandle(hShellOutput); hShellOutput = NULL; }
}

static void run_command(void) {
    char command[4096];
    GetWindowTextA(hCommand, command, sizeof(command));
    if (!command[0]) { SetWindowTextA(hStatus, "Type a command first."); return; }
    if (!start_shell_server()) { SetWindowTextA(hStatus, "Could not start persistent shell session."); return; }
    char line[4100];
    int n = snprintf(line, sizeof(line), "%s\n", command);
    DWORD written = 0;
    append_text("\r\n> "); append_text(command); append_text("\r\n");
    add_history(command);
    if (n < 0 || !WriteFile(hShellInput, line, (DWORD)n, &written, NULL) || written != (DWORD)n) {
        append_text("Failed to send command to shell process.\r\n");
        SetWindowTextA(hStatus, "Command send failed."); return;
    }
    SetWindowTextA(hStatus, "Command sent to persistent WinShell session...");
    SetWindowTextA(hCommand, ""); SetFocus(hCommand);
}

static LRESULT CALLBACK command_edit_proc(HWND edit, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_KEYDOWN && wp == VK_RETURN) { run_command(); return 0; }
    return CallWindowProcA(oldCommandProc, edit, msg, wp, lp);
}

static void apply_theme(HWND hwnd) {
    set_theme();
    InvalidateRect(hwnd, NULL, TRUE);
    InvalidateRect(hCommand, NULL, TRUE);
    InvalidateRect(hOutput, NULL, TRUE);
    InvalidateRect(hHistory, NULL, TRUE);
    InvalidateRect(hStatus, NULL, TRUE);
}

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        hMainWindow = hwnd;
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        CreateWindowA("STATIC", "WINSHELL", WS_CHILD | WS_VISIBLE, 20, 14, 160, 28, hwnd, NULL, NULL, NULL);
        CreateWindowA("STATIC", "A lightweight Windows command shell", WS_CHILD | WS_VISIBLE, 20, 40, 360, 22, hwnd, NULL, NULL, NULL);
        hHistory = CreateWindowExA(0, "COMBOBOX", "", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 20, 76, 300, 240, hwnd, (HMENU)ID_HISTORY, NULL, NULL);
        hCommand = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "help", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 20, 116, 540, 34, hwnd, (HMENU)ID_COMMAND, NULL, NULL);
        oldCommandProc = (WNDPROC)SetWindowLongPtrA(hCommand, GWLP_WNDPROC, (LONG_PTR)command_edit_proc);
        CreateWindowA("BUTTON", "Run", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 570, 116, 86, 34, hwnd, (HMENU)ID_RUN, NULL, NULL);
        CreateWindowA("BUTTON", "Clear output", WS_CHILD | WS_VISIBLE, 20, 160, 110, 30, hwnd, (HMENU)ID_CLEAR, NULL, NULL);
        CreateWindowA("BUTTON", "Dark mode: ON", WS_CHILD | WS_VISIBLE, 140, 160, 130, 30, hwnd, (HMENU)ID_THEME, NULL, NULL);
        hOutput = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "Welcome to WinShell. Type help to see available commands.\r\n", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL, 20, 204, 636, 330, hwnd, (HMENU)ID_OUTPUT, NULL, NULL);
        hStatus = CreateWindowA("STATIC", "Ready", WS_CHILD | WS_VISIBLE, 20, 544, 636, 24, hwnd, NULL, NULL, NULL);
        apply_theme(hwnd);
        return 0;
    }
    case WM_SHELL_OUTPUT: {
        char *chunk = (char*)lp; if (chunk) { append_text(chunk); free(chunk); }
        return 0;
    }
    case WM_SHELL_CLOSED:
        SetWindowTextA(hStatus, "Shell session closed."); return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_RUN && (HIWORD(wp) == BN_CLICKED || HIWORD(wp) == 0)) { run_command(); return 0; }
        if (LOWORD(wp) == ID_CLEAR) { SetWindowTextA(hOutput, "Output cleared.\r\n"); SetWindowTextA(hStatus, "Ready"); return 0; }
        if (LOWORD(wp) == ID_THEME) {
            darkMode = !darkMode;
            SetWindowTextA(GetDlgItem(hwnd, ID_THEME), darkMode ? "Dark mode: ON" : "Dark mode: OFF");
            apply_theme(hwnd); return 0;
        }
        if (LOWORD(wp) == ID_HISTORY && HIWORD(wp) == CBN_SELCHANGE) {
            int index = (int)SendMessageA(hHistory, CB_GETCURSEL, 0, 0);
            if (index != CB_ERR) { char value[4096]; SendMessageA(hHistory, CB_GETLBTEXT, index, (LPARAM)value); SetWindowTextA(hCommand, value); SetFocus(hCommand); }
            return 0;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_RETURN && GetFocus() == hCommand) { run_command(); return 0; }
        break;
    case WM_CTLCOLOREDIT: {
        HDC dc = (HDC)wp; SetTextColor(dc, textColor); SetBkColor(dc, inputColor); return (LRESULT)hPanel;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp; SetTextColor(dc, textColor); SetBkColor(dc, bgColor); return (LRESULT)hBackground;
    }
    case WM_CTLCOLORLISTBOX: {
        HDC dc = (HDC)wp; SetTextColor(dc, textColor); SetBkColor(dc, inputColor); return (LRESULT)hPanel;
    }
    case WM_ERASEBKGND: {
        RECT r; GetClientRect(hwnd, &r); FillRect((HDC)wp, &r, hBackground); return 1;
    }
    case WM_SIZE: {
        int w = LOWORD(lp), h = HIWORD(lp);
        MoveWindow(hHistory, 20, 76, w - 40, 220, TRUE);
        MoveWindow(hCommand, 20, 116, w - 136, 34, TRUE);
        MoveWindow(GetDlgItem(hwnd, ID_RUN), w - 106, 116, 86, 34, TRUE);
        MoveWindow(hOutput, 20, 204, w - 40, h - 250, TRUE);
        MoveWindow(hStatus, 20, h - 34, w - 40, 24, TRUE);
        return 0;
    }
    case WM_DESTROY:
        stop_shell_server();
        if (hBackground) DeleteObject(hBackground);
        if (hPanel) DeleteObject(hPanel);
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE prev, LPSTR cmd, int show) {
    (void)prev; (void)cmd; (void)show;
    GetModuleFileNameA(NULL, shellPath, sizeof(shellPath));
    char *slash = strrchr(shellPath, '\\');
    if (slash) snprintf(slash + 1, sizeof(shellPath) - (size_t)(slash + 1 - shellPath), "winshell.exe");
    if (GetFileAttributesA(shellPath) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxA(NULL, "winshell.exe must be in the same folder as winshell_gui.exe.", "WinShell", MB_ICONERROR);
        return 1;
    }
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    WNDCLASSA wc; ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = wndproc; wc.hInstance = instance; wc.lpszClassName = "WinShellGuiClass";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hbrBackground = NULL;
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA(wc.lpszClassName, "WinShell | Command Center", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 720, 640, NULL, NULL, instance, NULL);
    if (!hwnd) return 1;
    MSG message;
    while (GetMessageA(&message, NULL, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageA(&message); }
    return (int)message.wParam;
}
