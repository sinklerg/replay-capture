// Native controls keep keyboard navigation, popup menus and accessibility.
#define BG RGB(16,16,16)
#define PANEL RGB(39,39,39)
#define HOVER RGB(55,55,55)
#define LINE RGB(62,62,62)
#define INK RGB(248,248,248)
#define LABEL RGB(191,191,191)
#define MUTED RGB(145,145,145)
#define ACCENT RGB(118,185,0)
static HBRUSH background, listBackground;
static HFONT heading, strong, hintFont;
static UINT dpi;
static HWND hovered;

static int px(int n) { return MulDiv(n, dpi, 96); }

static void box(HDC dc, RECT r, COLORREF fill, COLORREF edge, int radius) {
    SelectObject(dc, GetStockObject(DC_PEN));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCPenColor(dc, edge);
    SetDCBrushColor(dc, fill);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
}

static void label(HDC dc, RECT r, const WCHAR *text, COLORREF color, UINT flags) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &r, DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | flags);
}

static void drawListItem(DRAWITEMSTRUCT *item) {
    RECT r = item->rcItem;
    HDC dc = item->hDC;
    if (item->CtlID == 126) {
        FillRect(dc, &r, background);
        int size = min(r.right, r.bottom);
        HICON icon = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCE(1),
                                      IMAGE_ICON, size, size, LR_SHARED);
        DrawIconEx(dc, (r.right-size)/2, (r.bottom-size)/2, icon, size, size, 0, NULL, DI_NORMAL);
        return;
    }
    if (item->CtlID == 123) {
        FillRect(dc, &r, background);
        COLORREF dot = !running ? MUTED : pausedAt ? RGB(247,192,103) : ACCENT;
        box(dc, r, dot, dot, r.right);
        return;
    }
    if (item->CtlType == ODT_STATIC) {
        FillRect(dc, &r, background);
        r.bottom = r.top + 1;
        SetDCBrushColor(dc, LINE);
        FillRect(dc, &r, GetStockObject(DC_BRUSH));
        return;
    }
    bool selectedRow = item->itemState & ODS_SELECTED;
    SetDCBrushColor(dc, selectedRow ? HOVER : PANEL);
    FillRect(dc, &r, GetStockObject(DC_BRUSH));
    if (item->itemID != (UINT)-1) {
        WCHAR text[256];
        SendMessageW(item->hwndItem, CB_GETLBTEXT, item->itemID, (LPARAM)text);
        r.left += px(9);
        label(dc, r, text, selectedRow ? ACCENT : INK, DT_END_ELLIPSIS);
    }
}

static bool isList(int id) {
    return (id >= 102 && id <= 107) || (id >= 310 && id <= 325);
}

static void drawSlider(NMCUSTOMDRAW *item) {
    HWND slider = item->hdr.hwndFrom;
    HDC dc = item->hdc;
    RECT r, thumb;
    GetClientRect(slider, &r);
    SendMessageW(slider, TBM_GETTHUMBRECT, 0, (LPARAM)&thumb);
    int saved = SaveDC(dc);
    FillRect(dc, &r, background);
    bool enabled = IsWindowEnabled(slider);
    int x = (thumb.left + thumb.right) / 2, y = r.bottom / 2;
    int radius = px(6);
    RECT rail = {px(4), y-px(2), r.right-px(4), y+px(2)};
    box(dc, rail, LINE, LINE, px(3));
    rail.right = x;
    COLORREF fill = enabled ? ACCENT : MUTED;
    box(dc, rail, fill, fill, px(3));
    RECT grip = {x-radius,y-radius,x+radius,y+radius};
    bool focus = GetFocus() == slider;
    if (focus) {
        RECT outline = grip;
        InflateRect(&outline, px(2), px(2));
        box(dc, outline, BG, ACCENT, px(16));
    }
    box(dc, grip, enabled ? INK : MUTED, enabled ? INK : MUTED, px(12));
    RestoreDC(dc, saved);
}

static void drawControl(HWND control, HDC dc) {
    int id = GetDlgCtrlID(control);
    RECT r;
    GetClientRect(control, &r);
    bool active = IsWindowEnabled(control);
    bool hover = active && control == hovered;
    bool focus = control == GetFocus() && !(SendMessageW(control, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
    bool checked = false;
    WCHAR text[MAX_PATH] = {0};
    GetWindowTextW(control, text, ARRAYSIZE(text));
    HFONT font = (HFONT)SendMessageW(control, WM_GETFONT, 0, 0);
    SelectObject(dc, font);
    FillRect(dc, &r, background);
    int middle = r.bottom / 2;
    COLORREF surface = hover ? HOVER : PANEL;
    COLORREF edge = focus ? ACCENT : hover ? MUTED : LINE;
    COLORREF color = active ? INK : LABEL;
    if ((id >= 130 && id <= 134) || id == 137 || id == 138 || id == 146 || id == 147) {
        checked = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
        if (checked) surface = RGB(36,50,16);
        box(dc, r, surface, focus ? INK : surface, 1);
        if (checked) {
            RECT bar = {0, r.bottom-px(2), r.right, r.bottom};
            box(dc, bar, ACCENT, ACCENT, 1);
            SelectObject(dc, strong);
        }
        label(dc, r, text, checked ? RGB(155,221,43) : active ? INK : MUTED, DT_CENTER);
    } else if (id == 112) {
        box(dc, r, surface, assigningKey ? ACCENT : edge, px(3));
        r.left += px(10);
        r.right -= px(9);
        SIZE keyWidth = {0};
        SelectObject(dc, strong);
        GetTextExtentPoint32W(dc, text, (int)wcslen(text), &keyWidth);
        if (active && !assigningKey && keyWidth.cx + px(64) <= r.right - r.left) {
            SelectObject(dc, hintFont);
            label(dc, r, L"Изменить", ACCENT, DT_RIGHT);
            r.right -= px(64);
        }
        SelectObject(dc, keyWidth.cx <= r.right - r.left ? strong : hintFont);
        label(dc, r, text, assigningKey ? ACCENT : color, DT_END_ELLIPSIS);
    } else if (isList(id)) {
        if (advanced[ring.live] && id>=103 && id<=105) {
            const Tuning *t = &custom[ring.live];
            if (id==103) {
                if (t->height) StrFormat(text,L"%up",t->height);
                else wcscpy_s(text,ARRAYSIZE(text),L"Исходное");
            } else if (id==104) StrFormat(text,L"%u",t->fps);
            else if (t->mode == RATE_QP) StrFormat(text,L"QP %u",t->qp);
            else StrFormat(text,L"%u",t->mbps);
            box(dc,r,PANEL,PANEL,px(3));
            label(dc,r,text,INK,DT_CENTER);
            return;
        }
        box(dc, r, active ? surface : RGB(29,29,29), active ? edge : PANEL, px(3));
        int x = r.right - px(14);
        HPEN pen = CreatePen(PS_SOLID, px(1), active ? LABEL : MUTED);
        HGDIOBJ old = SelectObject(dc, pen);
        MoveToEx(dc, x-px(4), middle-px(2), NULL);
        LineTo(dc, x, middle+px(2));
        LineTo(dc, x+px(4)+1, middle-px(2)-1);
        SelectObject(dc, old);
        DeleteObject(pen);
        r.left += px(10);
        r.right -= px(23);
        label(dc, r, text, color, DT_END_ELLIPSIS);
    } else if (id == 143) {
        checked = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
        RECT square = {0,middle-px(8),px(16),middle+px(8)};
        box(dc,square,checked ? ACCENT : PANEL,checked || focus ? ACCENT : MUTED,px(3));
        if (checked) {
            HPEN pen = CreatePen(PS_SOLID,px(2),BG);
            HGDIOBJ old = SelectObject(dc,pen);
            MoveToEx(dc,px(3),middle,NULL);
            LineTo(dc,px(7),middle+px(4));
            LineTo(dc,px(13),middle-px(4));
            SelectObject(dc,old);
            DeleteObject(pen);
        }
        r.left = px(23);
        label(dc,r,text,focus ? ACCENT : color,DT_END_ELLIPSIS);
    } else if (id == 108 || id == 110 || id == 113 || id == 120 || id == 125 || id == 142) {
        checked = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
        COLORREF fill = checked ? (active ? ACCENT : RGB(86,120,34)) : (hover ? MUTED : RGB(82,82,82));
        RECT track = {0, middle-px(8), px(29), middle+px(8)};
        box(dc, track, fill, fill, px(16));
        int x = checked ? px(15) : px(2);
        RECT thumb = {x, middle-px(6), x+px(12), middle+px(6)};
        box(dc, thumb, checked ? BG : INK, checked ? BG : INK, px(12));
        r.left += px(36);
        label(dc, r, text, focus ? ACCENT : color, DT_END_ELLIPSIS);
    } else if (id == 116 || id == 148) {
        COLORREF stroke = hover || focus ? ACCENT : LABEL;
        RECT tab = {0, middle-px(6), px(8), middle-px(1)};
        RECT body = {0, middle-px(4), px(17), middle+px(7)};
        box(dc, tab, stroke, stroke, px(3));
        box(dc, body, BG, stroke, px(3));
        r.left = px(25);
        label(dc, r, text, stroke, DT_PATH_ELLIPSIS);
    } else {
        bool pressed = (SendMessageW(control, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
        if (active && (id == IDOK || (id == 118 && !running) || (id == 117 && !ring.live))) {
            surface = pressed ? RGB(97,151,0) : hover ? RGB(146,211,24) : ACCENT;
            edge = focus ? INK : surface;
            color = BG;
        } else if (id == 118) {
            edge = hover ? INK : LABEL;
        } else if (!active) color = MUTED;
        if ((id != 115 && id != 154) || hover || focus) box(dc, r, surface, edge, px(3));
        else color = ACCENT;
        SelectObject(dc, strong);
        if (pressed) OffsetRect(&r, 0, 1);
        label(dc, r, text, color, DT_CENTER);
    }
}

static LRESULT CALLBACK controlProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l,
                                    UINT_PTR subclass, DWORD_PTR data) {
    switch (msg) {
    case WM_MOUSEMOVE:
        if (hovered != hwnd) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            hovered = hwnd;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        break;
    case WM_MOUSELEAVE:
        if (hovered == hwnd) hovered = NULL;
        InvalidateRect(hwnd, NULL, FALSE);
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_PRINTCLIENT:
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &ps) : (HDC)w;
        int saved = SaveDC(dc);
        drawControl(hwnd, dc);
        RestoreDC(dc, saved);
        if (msg == WM_PAINT) EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_SETTEXT: case WM_ENABLE:
    case BM_SETCHECK: case BM_SETSTATE: case CB_SETCURSEL: case WM_LBUTTONUP:
    case WM_KEYUP: case WM_UPDATEUISTATE:
        InvalidateRect(hwnd, NULL, FALSE);
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(hwnd, controlProc, subclass);
        break;
    }
    return DefSubclassProc(hwnd, msg, w, l);
}

static UINT systemDpi(void) {
    HDC dc = GetDC(NULL);
    UINT value = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    return value ? value : 96;
}

static void styleList(HWND child) {
    SendMessageW(child, CB_SETITEMHEIGHT, (WPARAM)-1, px(27));
    SendMessageW(child, CB_SETITEMHEIGHT, 0, px(28));
    SendMessageW(child, CB_SETDROPPEDWIDTH, px(144), 0);
    SetWindowSubclass(child, controlProc, 1, 0);
}

static void initAppearance(void) {
    BOOL dark = TRUE;
    if (FAILED(DwmSetWindowAttribute(window, 20, &dark, sizeof(dark))))
        DwmSetWindowAttribute(window, 19, &dark, sizeof(dark));
    background = CreateSolidBrush(BG);
    listBackground = CreateSolidBrush(PANEL);
    LOGFONTW style;
    GetObjectW((HFONT)SendMessageW(window, WM_GETFONT, 0, 0), sizeof(style), &style);
    style.lfWeight = FW_SEMIBOLD;
    strong = CreateFontIndirectW(&style);
    style.lfHeight = -px(21);
    heading = CreateFontIndirectW(&style);
    style.lfHeight = -px(12);
    style.lfWeight = FW_NORMAL;
    hintFont = CreateFontIndirectW(&style);
    SendDlgItemMessageW(window, 119, WM_SETFONT, (WPARAM)hintFont, FALSE);
    SendDlgItemMessageW(window, 153, WM_SETFONT, (WPARAM)hintFont, FALSE);
    SendDlgItemMessageW(window, 149, WM_SETFONT, (WPARAM)hintFont, FALSE);
    for (int id = 146; id <= 148; ++id) SetWindowSubclass(GetDlgItem(window, id), controlProc, 1, 0);
    SetWindowSubclass(GetDlgItem(window, 154), controlProc, 1, 0);
    for (int id = 102; id <= 144; ++id) {
        HWND child = GetDlgItem(window, id);
        if (!child || id == 119 || id == 135 || id == 136 || (id > 120 && id != 125 && id < 130)) continue;
        if (id == 109 || id == 111) {
            SendMessageW(child, TBM_SETRANGE, FALSE, MAKELPARAM(0, 150));
            SendMessageW(child, TBM_SETPAGESIZE, 0, 10);
            continue;
        }
        if (isList(id)) styleList(child);
        else SetWindowSubclass(child, controlProc, 1, 0);
    }
}

static void freeAppearance(void) {
    DeleteObject(background);
    DeleteObject(listBackground);
    DeleteObject(heading);
    DeleteObject(strong);
    DeleteObject(hintFont);
}
