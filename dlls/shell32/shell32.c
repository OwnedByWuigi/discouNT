#include <stdint.h>
#include "windows.h"
#include "shellapi.h"
#include "shlobj.h"
#include "wingdi.h"
#include "string.h"
#include "core/version.h"

static WCHAR g_about_caption[128];
static WCHAR g_about_other[256];
static int g_about_result = IDOK;
static HICON g_about_icon = 0;

/* Explorer traditionally calls shell32 ordinal 61.  Our ELF DLL exports by
   name, so provide the public spelling and let Explorer resolve it safely.

   The Start menu's "Run..." item shows a real Run dialog: an Open: field
   with OK/Cancel, and the typed command line is executed through
   ShellExecuteW.  The child controls are USER32's built-in Edit/Button/
   Static types, which it paints, focuses and feeds keyboard input to. */

#define IDC_RUN_OPEN 1001

extern void SerialPutString(const char *text);
#define RUN_TRACE(s) SerialPutString("[SHELL32] " s "\r\n")

static int g_run_result = IDCANCEL;

static void sh_ensure_control_classes(void)
{
    static int done = 0;
    static const WCHAR *names[] = { L"Edit", L"Button", L"Static" };
    int i;
    if (done) return;
    done = 1;
    for (i = 0; i < 3; i++) {
        WNDCLASSW wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpszClassName = names[i];
        /* RegisterClassW fails harmlessly when user32 already knows the
           built-in control class (e.g. from a dialog template). */
        RegisterClassW(&wc);
    }
}

static void sh_run_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_CLOSE:
        RUN_TRACE("Run dialog: WM_CLOSE");
        DestroyWindow(hwnd);
        return;
    case WM_COMMAND:
        RUN_TRACE("Run dialog: WM_COMMAND");
        if (LOWORD(wParam) == IDOK) {
            WCHAR cmd[260];
            int i = 0;
            if (GetDlgItemTextW(hwnd, IDC_RUN_OPEN, cmd, 256) > 0) {
                /* split "program arguments" at the first space */
                while (cmd[i] && cmd[i] != L' ') i++;
                if (cmd[i]) {
                    cmd[i] = 0;
                    ShellExecuteW(hwnd, NULL, cmd, cmd + i + 1, NULL, SW_SHOWNORMAL);
                } else {
                    ShellExecuteW(hwnd, NULL, cmd, NULL, NULL, SW_SHOWNORMAL);
                }
            }
            g_run_result = IDOK;
            DestroyWindow(hwnd);
            return;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(hwnd);
            return;
        }
        break;
    default:
        break;
    }
    DefWindowProcW(hwnd, msg, wParam, lParam);
}

void WINAPI RunFileDlg(HWND owner, HICON icon, const char *dir,
                       const char *title, const char *desc, DWORD flags)
{
    static int class_registered = 0;
    WNDCLASSW wc;
    MSG msg;
    HWND hwnd, edit;
    int x, y;

    (void)icon;
    (void)dir;
    (void)title;
    (void)desc;
    (void)flags;
    (void)owner;

    RUN_TRACE("RunFileDlg entered");

    sh_ensure_control_classes();

    if (!class_registered) {
        memset(&wc, 0, sizeof(wc));
        wc.lpszClassName = L"ShellRunWindow";
        wc.lpfnWndProc = (WNDPROC)sh_run_wndproc;
        if (!RegisterClassW(&wc)) { RUN_TRACE("RunFileDlg: RegisterClassW failed"); return; }
        class_registered = 1;
        RUN_TRACE("RunFileDlg: class registered");
    }

    x = (GetSystemMetrics(SM_CXSCREEN) - 262) / 2;
    y = (GetSystemMetrics(SM_CYSCREEN) - 84) / 2;
    if (x < 0) x = 40;
    if (y < 0) y = 40;

    g_run_result = IDCANCEL;
    hwnd = CreateWindowExW(0, L"ShellRunWindow", L"Run",
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                           x, y, 262, 84, NULL, NULL, NULL, NULL);
    if (!hwnd) { RUN_TRACE("RunFileDlg: CreateWindowExW failed"); return; }
    RUN_TRACE("RunFileDlg: window created");

    CreateWindowExW(0, L"Static", L"Open:", WS_CHILD | WS_VISIBLE,
                    10, 11, 34, 10, hwnd, NULL, NULL, NULL);
    edit = CreateWindowExW(0, L"Edit", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                           48, 8, 202, 14, hwnd, (HMENU)(uintptr_t)IDC_RUN_OPEN, NULL, NULL);
    CreateWindowExW(0, L"Button", L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                    144, 36, 52, 16, hwnd, (HMENU)(uintptr_t)IDOK, NULL, NULL);
    CreateWindowExW(0, L"Button", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                    200, 36, 52, 16, hwnd, (HMENU)(uintptr_t)IDCANCEL, NULL, NULL);

    RUN_TRACE("RunFileDlg: controls created");
    if (!edit) RUN_TRACE("RunFileDlg: edit control missing");

    if (edit) SetFocus(edit);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    /* Modal loop, same pattern as the About dialog: the dialog owns the
       thread until OK/Cancel destroys the window. */
    RUN_TRACE("RunFileDlg: entering modal loop");
    while (IsWindow(hwnd) && GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    RUN_TRACE("RunFileDlg: modal loop exited");
}

static int sh_wstrlen(const WCHAR *s) {
    int n = 0;
    if (!s) return 0;
    while (s[n]) n++;
    return n;
}

static void sh_wstrcpy(WCHAR *dst, const WCHAR *src, int max_chars) {
    int i = 0;
    if (!dst || max_chars <= 0) return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && i < max_chars - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = 0;
}

static void sh_ansi_to_wide(WCHAR *dst, const char *src, int max_chars) {
    int i = 0;
    if (!dst || max_chars <= 0) return;
    if (!src) {
        dst[0] = 0;
        return;
    }
    while (src[i] && i < max_chars - 1) {
        dst[i] = (unsigned char)src[i];
        i++;
    }
    dst[i] = 0;
}

static int sh_append_ansi(WCHAR *dst, int pos, int max, const char *src) {
    int i = 0;
    if (!dst || !src || max <= 0) return pos;
    while (src[i] && pos < max - 1) dst[pos++] = (unsigned char)src[i++];
    dst[pos] = 0;
    return pos;
}

static int sh_append_wide(WCHAR *dst, int pos, int max, const WCHAR *src) {
    int i = 0;
    if (!dst || !src || max <= 0) return pos;
    while (src[i] && pos < max - 1) dst[pos++] = src[i++];
    dst[pos] = 0;
    return pos;
}

static int sh_append_uint(WCHAR *dst, int pos, int max, unsigned value) {
    WCHAR temp[16];
    int count = 0;
    if (value == 0) {
        if (pos < max - 1) dst[pos++] = L'0';
        dst[pos] = 0;
        return pos;
    }
    while (value && count < 16) {
        temp[count++] = (WCHAR)(L'0' + (value % 10));
        value /= 10;
    }
    while (count-- && pos < max - 1) dst[pos++] = temp[count];
    dst[pos] = 0;
    return pos;
}

static void sh_build_version_line(WCHAR *dst, int max_chars) {
    OSVERSIONINFOW ver;
    int pos = 0;
    if (!dst || max_chars <= 0) return;
    ver.dwOSVersionInfoSize = sizeof(ver);
    if (!GetVersionExW(&ver)) {
        sh_wstrcpy(dst, L"Version information unavailable", max_chars);
        return;
    }
    pos = sh_append_ansi(dst, pos, max_chars, "Reporting as NT version ");
    pos = sh_append_uint(dst, pos, max_chars, ver.dwMajorVersion);
    if (pos < max_chars - 1) dst[pos++] = L'.';
    pos = sh_append_uint(dst, pos, max_chars, ver.dwMinorVersion);
    pos = sh_append_ansi(dst, pos, max_chars, " (build ");
    pos = sh_append_uint(dst, pos, max_chars, ver.dwBuildNumber);
    pos = sh_append_ansi(dst, pos, max_chars, ")");
    dst[pos] = 0;
}

static int sh_point_in_rect(int x, int y, const RECT *rc) {
    if (!rc) return 0;
    return x >= rc->left && x < rc->right && y >= rc->top && y < rc->bottom;
}

static void sh_about_wndproc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    RECT rc;
    RECT ok_rc;
    ok_rc.left = 198;
    ok_rc.top = 180;
    ok_rc.right = 280;
    ok_rc.bottom = 204;

    switch (msg) {
    case WM_LBUTTONDOWN:
        {
            int x = (short)(lParam & 0xFFFF);
            int y = (short)((lParam >> 16) & 0xFFFF);
            if (sh_point_in_rect(x, y, &ok_rc)) {
                g_about_result = IDOK;
                DestroyWindow(hwnd);
            }
        }
        return;
    case WM_KEYDOWN:
        if (wParam == VK_RETURN || wParam == 0x1B) {
            g_about_result = IDOK;
            DestroyWindow(hwnd);
            return;
        }
        break;
    case WM_CLOSE:
        g_about_result = IDCANCEL;
        DestroyWindow(hwnd);
        return;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            HBRUSH bg = CreateSolidBrush(RGB(192, 192, 192));
            HBRUSH white = CreateSolidBrush(RGB(255, 255, 255));
            HBRUSH blue = CreateSolidBrush(RGB(0, 0, 128));
            HBRUSH button = CreateSolidBrush(RGB(224, 224, 224));
            WCHAR line[128];
            int ok_text_x;

            GetClientRect(hwnd, &rc);
            FillRect(hdc, &rc, bg);

            rc.left = 12; rc.top = 20; rc.right = 466; rc.bottom = 164;
            FillRect(hdc, &rc, white);
            Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);

            rc.left = 24; rc.top = 32; rc.right = 96; rc.bottom = 104;
            FillRect(hdc, &rc, white);
            Rectangle(hdc, rc.left, rc.top, rc.right, rc.bottom);

            SetTextColor(hdc, RGB(0,0,0));
            TextOutW(hdc, 116, 42, L"discouNT", -1);
            sh_build_version_line(line, 128);
            TextOutW(hdc, 116, 62, line, -1);

            if (g_about_other[0]) TextOutW(hdc, 24, 134, g_about_other, -1);

            FillRect(hdc, &ok_rc, button);
            Rectangle(hdc, ok_rc.left, ok_rc.top, ok_rc.right, ok_rc.bottom);
            ok_text_x = ok_rc.left + 28;
            TextOutW(hdc, ok_text_x, ok_rc.top + 7, L"OK", -1);

            DeleteObject(button);
            DeleteObject(white);
            DeleteObject(bg);
            EndPaint(hwnd, &ps);
        }
        return;
    default:
        break;
    }
    DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int sh_run_about_window(const WCHAR *caption, const WCHAR *other) {
    static int class_registered = 0;
    WNDCLASSW wc;
    MSG msg;
    HWND hwnd;

    sh_wstrcpy(g_about_caption, caption ? caption : L"About Windows", 128);
    sh_wstrcpy(g_about_other, other ? other : L"", 256);
    g_about_result = IDOK;

    if (!class_registered) {
        memset(&wc, 0, sizeof(wc));
        wc.lpszClassName = L"ShellAboutWindow";
        wc.lpfnWndProc = (WNDPROC)sh_about_wndproc;
        if (!RegisterClassW(&wc)) return 0;
        class_registered = 1;
    }

    hwnd = CreateWindowExW(0, L"ShellAboutWindow", g_about_caption[0] ? g_about_caption : L"About Windows",
                           WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                           120, 90, 480, 244, NULL, NULL, NULL, NULL);
    if (!hwnd) return 0;

    if (g_about_icon) {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)g_about_icon);
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)g_about_icon);
    }

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    while (IsWindow(hwnd) && GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return g_about_result;
}

__attribute__((stdcall)) int DllMain(void *hModule, uint32_t reason, void *lpReserved) {
    (void)hModule;
    (void)reason;
    (void)lpReserved;
    return 1;
}

BOOL WINAPI Shell_NotifyIconW(DWORD dwMessage, PNOTIFYICONDATAW lpData) {
    (void)dwMessage;
    (void)lpData;
    return 1;
}

int WINAPI ShellAboutA(HWND hWnd, LPCSTR szApp, LPCSTR szOtherStuff, HICON hIcon) {
    WCHAR caption[128];
    WCHAR other[256];
    (void)hWnd;
    g_about_icon = (HICON)hIcon;
    sh_ansi_to_wide(caption, szApp ? szApp : "About Windows", 128);
    sh_ansi_to_wide(other, szOtherStuff ? szOtherStuff : "", 256);
    return sh_run_about_window(caption, other);
}

int WINAPI ShellAboutW(HWND hWnd, LPCWSTR szApp, LPCWSTR szOtherStuff, HICON hIcon) {
    (void)hWnd;
    g_about_icon = (HICON)hIcon;
    return sh_run_about_window(szApp, szOtherStuff);
}

HICON WINAPI ExtractIconA(HINSTANCE instance, LPCSTR file, UINT index) {
    (void)instance; (void)file; (void)index;
    return LoadIconW(0, IDI_WINLOGO);
}

HINSTANCE WINAPI ShellExecuteW(HWND hwnd,LPCWSTR operation,LPCWSTR file,LPCWSTR parameters,LPCWSTR directory,INT show) {
    STARTUPINFOW startup;
    PROCESS_INFORMATION process;
    WCHAR command[512];
    int pos=0,i;
    (void)hwnd;(void)operation;
    if(!file||!file[0])return (HINSTANCE)(ULONG_PTR)2;
    for(i=0;file[i]&&pos<510;i++)command[pos++]=file[i];
    if(parameters&&parameters[0]&&pos<510){command[pos++]=L' ';for(i=0;parameters[i]&&pos<511;i++)command[pos++]=parameters[i];}
    command[pos]=0;
    memset(&startup,0,sizeof(startup));memset(&process,0,sizeof(process));startup.cb=sizeof(startup);startup.dwFlags=STARTF_USESHOWWINDOW;startup.wShowWindow=(WORD)show;
    if(!CreateProcessW(file,command,0,0,FALSE,0,0,directory,&startup,&process))return (HINSTANCE)(ULONG_PTR)2;
    CloseHandle(process.hThread);CloseHandle(process.hProcess);
    return (HINSTANCE)(ULONG_PTR)33;
}
HINSTANCE WINAPI ShellExecuteA(HWND hwnd,LPCSTR operation,LPCSTR file,LPCSTR parameters,LPCSTR directory,INT show) {
    WCHAR wfile[260], wparams[512], wdir[260], wop[32];
    sh_ansi_to_wide(wfile,file,260); sh_ansi_to_wide(wparams,parameters,512);
    sh_ansi_to_wide(wdir,directory,260); sh_ansi_to_wide(wop,operation,32);
    return ShellExecuteW(hwnd,wop,wfile,parameters?wparams:0,directory?wdir:0,show);
}

static uint32_t sh_link_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int sh_link_string(const uint8_t *info, uint32_t size, uint32_t offset,
                          int unicode, WCHAR *out, uint32_t capacity) {
    uint32_t i = 0;
    if (!offset || offset >= size || !capacity) return 0;
    if (unicode) {
        while (offset + i * 2 + 1 < size && i < capacity - 1) {
            WCHAR ch = (WCHAR)(info[offset + i * 2] |
                               ((uint16_t)info[offset + i * 2 + 1] << 8));
            if (!ch) {
                out[i] = 0;
                return 1;
            }
            out[i++] = ch;
        }
    } else {
        while (offset + i < size && i < capacity - 1) {
            uint8_t ch = info[offset + i];
            if (!ch) {
                out[i] = 0;
                return 1;
            }
            out[i++] = ch;
        }
    }
    return 0;
}

static int sh_is_link_file(LPCWSTR path) {
    int length = sh_wstrlen(path);
    if (length < 4) return 0;
    path += length - 4;
    return path[0] == L'.' &&
           (path[1] == L'l' || path[1] == L'L') &&
           (path[2] == L'n' || path[2] == L'N') &&
           (path[3] == L'k' || path[3] == L'K');
}

static int sh_read_link_target(LPCWSTR path, WCHAR *target, uint32_t capacity) {
    static const uint8_t shell_link_clsid[16] =
        {0x01,0x14,0x02,0x00,0x00,0x00,0x00,0x00,
         0xC0,0x00,0x00,0x00,0x00,0x00,0x00,0x46};
    HANDLE file;
    uint8_t *data = NULL;
    DWORD size, read = 0;
    uint32_t link_size, header_size, base_offset, suffix_offset;
    uint32_t base_unicode_offset = 0, suffix_unicode_offset = 0;
    const uint8_t *info;
    WCHAR base[MAX_PATH], suffix[MAX_PATH];
    uint32_t pos = 0, i, base_length, suffix_length;
    int success = 0;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    size = GetFileSize(file, NULL);
    if (size < 80 || size > 65536) goto done;
    data = CoTaskMemAlloc(size);
    if (!data || !ReadFile(file, data, size, &read, NULL) || read != size)
        goto done;
    if (sh_link_u32(data) != 0x4C ||
        memcmp(data + 4, shell_link_clsid, sizeof(shell_link_clsid)) ||
        !(sh_link_u32(data + 20) & 0x2))
        goto done;

    info = data + 0x4C;
    link_size = sh_link_u32(info);
    header_size = sh_link_u32(info + 4);
    if (link_size < 0x1C || link_size > size - 0x4C ||
        header_size < 0x1C || header_size > link_size ||
        !(sh_link_u32(info + 8) & 1))
        goto done;
    base_offset = sh_link_u32(info + 16);
    suffix_offset = sh_link_u32(info + 24);
    if (header_size >= 0x24) {
        base_unicode_offset = sh_link_u32(info + 28);
        suffix_unicode_offset = sh_link_u32(info + 32);
    }

    if (base_unicode_offset && suffix_unicode_offset &&
        sh_link_string(info, link_size, base_unicode_offset, 1, base, MAX_PATH) &&
        sh_link_string(info, link_size, suffix_unicode_offset, 1, suffix, MAX_PATH)) {
        /* Prefer the Unicode paths when the shortcut provides them. */
    } else if (!sh_link_string(info, link_size, base_offset, 0, base, MAX_PATH) ||
               !sh_link_string(info, link_size, suffix_offset, 0, suffix, MAX_PATH)) {
        goto done;
    }

    if (!capacity) goto done;
    base_length = sh_wstrlen(base);
    suffix_length = sh_wstrlen(suffix);
    if (!base_length || base_length + (suffix_length ? suffix_length + 1 : 0) >= capacity)
        goto done;
    for (i = 0; i < base_length; i++)
        target[pos++] = base[i];
    if (suffix_length) {
        if (target[pos - 1] != L'\\' && target[pos - 1] != L'/')
            target[pos++] = L'\\';
        for (i = 0; i < suffix_length; i++)
            target[pos++] = suffix[i];
    }
    target[pos] = 0;
    success = 1;

done:
    if (data) CoTaskMemFree(data);
    CloseHandle(file);
    return success;
}

BOOL WINAPI ShellExecuteExW(LPSHELLEXECUTEINFOW info) {
    WCHAR id_path[MAX_PATH], link_target[MAX_PATH];
    LPCWSTR file;
    HINSTANCE result;
    if (!info) return FALSE;
    if ((info->fMask & SEE_MASK_IDLIST) && info->lpIDList) {
        if (!SHGetPathFromIDListW(info->lpIDList, id_path)) return FALSE;
        file = id_path;
    } else {
        file = info->lpFile;
    }
    if (sh_is_link_file(file)) {
        if (!sh_read_link_target(file, link_target, MAX_PATH)) {
            info->hInstApp = (HINSTANCE)(ULONG_PTR)2;
            return FALSE;
        }
        file = link_target;
    }
    result = ShellExecuteW(info->hwnd, info->lpVerb, file, info->lpParameters,
                           info->lpDirectory, info->nShow);
    info->hInstApp = result;
    return (ULONG_PTR)result > 32;
}
