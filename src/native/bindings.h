// Stored independently of keyboard layout. Only process the chosen key while recording.
#define KEY_MODS (MOD_SHIFT | MOD_CONTROL | MOD_ALT)
static DWORD binding;
static WCHAR keyName[80];
static bool hotkeyHeld, registered;
static USHORT rawUsage;

static bool isMouseKey(UINT key) {
    return key == VK_MBUTTON || key == VK_XBUTTON1 || key == VK_XBUTTON2;
}

static bool validBinding(DWORD value) {
    UINT k = LOWORD(value);
    return !(HIWORD(value) & ~KEY_MODS) && (isMouseKey(k) ||
        (k >= VK_BACK && k < 255 && k != VK_ESCAPE && k != VK_SHIFT && k != VK_MENU &&
         k != VK_CONTROL && k != VK_LWIN && k != VK_RWIN && k != VK_PACKET && k != VK_PROCESSKEY &&
         !(k >= VK_LSHIFT && k <= VK_RMENU)));
}

static void showBinding(void) {
    UINT key = LOWORD(binding), mods = HIWORD(binding);
    WCHAR name[40] = {0};
    if (key >= VK_F1 && key <= VK_F24) StrFormat(name, L"F%u", key - VK_F1 + 1);
    else if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) name[0] = (WCHAR)key;
    else if (isMouseKey(key)) StrFormat(name, L"Мышь %u", key - VK_MBUTTON + 3);
    else {
        UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
        LONG code = ((scan & 255) << 16) | ((scan >> 8) == 0xe0 ? 1<<24 : 0);
        if (!scan || !GetKeyNameTextW(code, name, ARRAYSIZE(name))) StrFormat(name, L"VK %u", key);
    }
    StrFormat(keyName, L"%s%s%s%s", mods & MOD_CONTROL ? L"Ctrl+" : L"",
              mods & MOD_ALT ? L"Alt+" : L"", mods & MOD_SHIFT ? L"Shift+" : L"", name);
    SetDlgItemTextW(window, 112, keyName);
}

static void loadBinding(void) {
    const DWORD old[] = {VK_F8, VK_F9, VK_F10, MAKELONG(VK_F8, MOD_CONTROL),
        MAKELONG(VK_F9, MOD_ALT), MAKELONG(VK_F10, MOD_CONTROL), MAKELONG(VK_F10, MOD_ALT), VK_F6};
    DWORD index = setting(112, 0);
    binding = setting(141, index < ARRAYSIZE(old) ? old[index] : VK_F8);
    if (!validBinding(binding)) binding = VK_F8;
    showBinding();
}

static UINT heldModifiers(bool async) {
    UINT mods = 0;
    const int keys[] = {VK_CONTROL, VK_MENU, VK_SHIFT};
    const UINT flags[] = {MOD_CONTROL, MOD_ALT, MOD_SHIFT};
    for (int i = 0; i < 3; ++i)
        if ((async ? GetAsyncKeyState(keys[i]) : GetKeyState(keys[i])) & 0x8000) mods |= flags[i];
    return mods;
}

static bool needRegistration(DWORD value) {
    // Let ordinary typing and mouse buttons through to the foreground application.
    UINT key = LOWORD(value);
    return !isMouseKey(key) && key != VK_F12 &&
           (HIWORD(value) || (key >= VK_F1 && key <= VK_F24));
}

static void finishBinding(const WCHAR *message) {
    assigningKey = false;
    showBinding();
    SetDlgItemTextW(window, 119, message);
}

static bool assignmentMessage(MSG *msg) {
    UINT key;
    switch (msg->message) {
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (msg->lParam & (1u<<30)) return true;
        key = (UINT)msg->wParam;
        if (key == VK_ESCAPE) {
            finishBinding(L"Назначение отменено.");
            return true;
        }
        break;
    case WM_MBUTTONDOWN: key = VK_MBUTTON; break;
    case WM_XBUTTONDOWN:
        key = HIWORD(msg->wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;
        break;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_NCLBUTTONDOWN:
        finishBinding(L"Назначение отменено.");
        return false;
    default: return false;
    }
    UINT mods = heldModifiers(false);
    DWORD next = MAKELONG(key, mods);
    if (!validBinding(next)) return true;
    if (needRegistration(next)) {
        if (!RegisterHotKey(window, 2, mods | MOD_NOREPEAT, key)) {
            finishBinding(L"Клавиша занята. Выберите другую.");
            return true;
        }
        UnregisterHotKey(window, 2);
    }
    if (RegSetKeyValueW(HKEY_CURRENT_USER, SETTINGS, L"Option141", REG_DWORD, &next, sizeof(next))) {
        finishBinding(L"Не удалось сохранить клавишу.");
        return true;
    }
    binding = next;
    finishBinding(L"Клавиша сохранения изменена.");
    return true;
}

static bool registerBinding(void) {
    if (needRegistration(binding)) {
        registered = RegisterHotKey(window, 1, HIWORD(binding) | MOD_NOREPEAT, LOWORD(binding)) != FALSE;
        if (!registered) return false;
    }
    RAWINPUTDEVICE device = {1, isMouseKey(LOWORD(binding)) ? 2 : 6, RIDEV_INPUTSINK, window};
    if (RegisterRawInputDevices(&device, 1, sizeof(device))) rawUsage = device.usUsage;
    return registered || rawUsage;
}

static void unregisterBinding(void) {
    if (registered) UnregisterHotKey(window, 1);
    if (rawUsage) {
        RAWINPUTDEVICE remove = {1, rawUsage, RIDEV_REMOVE, NULL};
        RegisterRawInputDevices(&remove, 1, sizeof(remove));
    }
    registered = hotkeyHeld = false;
    rawUsage = 0;
}

static bool rawPress(HRAWINPUT handle) {
    RAWINPUT input;
    UINT size = sizeof(input), key = LOWORD(binding), mods = HIWORD(binding);
    if (!rawUsage || GetRawInputData(handle, RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) == (UINT)-1)
        return false;
    if (input.header.dwType == RIM_TYPEMOUSE && isMouseKey(key)) {
        USHORT down = key == VK_MBUTTON ? RI_MOUSE_MIDDLE_BUTTON_DOWN :
            key == VK_XBUTTON1 ? RI_MOUSE_BUTTON_4_DOWN : RI_MOUSE_BUTTON_5_DOWN;
        if (!(input.data.mouse.usButtonFlags & down)) return false;
    } else if (input.header.dwType == RIM_TYPEKEYBOARD && input.data.keyboard.VKey == key) {
        if (input.data.keyboard.Flags & RI_KEY_BREAK) {
            hotkeyHeld = false;
            return false;
        }
        if (hotkeyHeld) return false;
        hotkeyHeld = true;
    } else return false;
    // Keep F8 working while holding Shift to sprint. Require all configured modifiers.
    if (!mods && key >= VK_F1 && key <= VK_F24) return true;
    UINT held = heldModifiers(true);
    return mods ? (held & mods) == mods : held == 0;
}
