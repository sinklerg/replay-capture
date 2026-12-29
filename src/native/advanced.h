// Stored per capture mode. Every field is range-checked before reaching the encoder.
static Tuning basicTuning(void) {
    Tuning t = defaults();
    t.height = heights[selected(103)];
    t.fps = rates[selected(104)];
    t.mbps = bitrates[selected(105)];
    t.peak = (t.mbps * 3 + 1)/2;
    return t;
}

static Tuning currentTuning(void) {
    return advanced[ring.live] ? custom[ring.live] : basicTuning();
}

static bool validTuning(const Tuning *t) {
    return t->codec <= 1 && t->preset >= 1 && t->preset <= 7 && t->mode <= RATE_QP &&
        t->passes <= 2 && (!t->height || (t->height >= 360 && t->height <= 2160 && !(t->height%2))) &&
        t->fps >= 15 && t->fps <= 144 && t->mbps >= 1 && t->mbps <= 200 &&
        t->peak >= 1 && t->peak <= 300 && (t->mode != RATE_VBR || t->peak >= t->mbps) &&
        t->qp >= 10 && t->qp <= 45 && t->keyMs >= 500 && t->keyMs <= 4000 &&
        t->aq <= 15 && t->profile <= 2 && t->aac >= 96 && t->aac <= 192 && !(t->aac % 32) &&
        t->mono <= 1 && t->highPass <= 200 && t->gateDb <= 65 && t->ratio <= 8 &&
        t->ceilingDb <= 6 && t->duckDb <= 24 && t->micMs >= -250 && t->micMs <= 250;
}

static const WCHAR *tuningKey[] = {L"ReplayTuning1", L"RecordingTuning1"};
static void loadTuning(void) {
    for (int i = 0; i < 2; ++i) {
        DWORD size = sizeof(Tuning);
        Tuning t;
        if (!RegGetValueW(HKEY_CURRENT_USER, SETTINGS, tuningKey[i], RRF_RT_REG_BINARY,
                          NULL, &t, &size) && size == sizeof(t) && validTuning(&t)) {
            custom[i] = t;
            advanced[i] = setting(150+i, 0) == 1;
        }
    }
}

static void choice(HWND h, int id, int value, int current, const WCHAR *label) {
    int index = (int)SendDlgItemMessageW(h, id, CB_ADDSTRING, 0, (LPARAM)label);
    SendDlgItemMessageW(h, id, CB_SETITEMDATA, index, value);
    if (!index || current == value) SendDlgItemMessageW(h, id, CB_SETCURSEL, index, 0);
}

static int valueOf(HWND h, int id) {
    int index = (int)SendDlgItemMessageW(h,id,CB_GETCURSEL,0,0);
    return (int)SendDlgItemMessageW(h,id,CB_GETITEMDATA,index,0);
}

static void numbers(HWND h, int id, int current, const int *values, int count,
                    const WCHAR *format, const WCHAR *zero) {
    for (int i = 0; i < count; ++i) {
        WCHAR label[40];
        StrFormat(label, format, values[i]);
        choice(h, id, values[i], current, !values[i] && zero ? zero : label);
    }
}

static void fillAdvanced(HWND h, Tuning t) {
    for (int i = 310; i <= 325; ++i) SendDlgItemMessageW(h,i,CB_RESETCONTENT,0,0);
    choice(h,310,0,t.codec,L"H.264");
    choice(h,310,1,t.codec,L"HEVC / H.265");
    const WCHAR *speeds[] = {L"P1 · Скорость", L"P2", L"P3", L"P4 · Баланс", L"P5", L"P6", L"P7 · Качество"};
    for (int j = 0; j < 7; ++j) choice(h,311,j+1,t.preset,speeds[j]);
    choice(h,312,RATE_VBR,t.mode,L"VBR");
    choice(h,312,RATE_CBR,t.mode,L"CBR");
    choice(h,312,RATE_QP,t.mode,L"CQP");
    choice(h,313,0,t.passes,L"Один");
    choice(h,313,1,t.passes,L"Два · ¼");
    choice(h,313,2,t.passes,L"Два · 1:1");
    const int sizes[] = {0,360,480,540,720,900,1080,1200,1440,1600,1800,2160};
    numbers(h,314,t.height,sizes,ARRAYSIZE(sizes),L"%dp",L"Исходное");
    choice(h,315,500,t.keyMs,L"0,5 с");
    for (int i = 1; i <= 4; ++i) {
        WCHAR label[16];
        StrFormat(label,L"%d с",i);
        choice(h,315,i*1000,t.keyMs,label);
    }
    for (int i = 0; i <= 15; ++i) {
        WCHAR label[16];
        StrFormat(label,L"%d",i);
        choice(h,316,i,t.aq,i ? label : L"Выкл.");
    }
    choice(h,317,0,t.profile,L"Авто");
    choice(h,317,1,t.profile,L"Main");
    choice(h,317,2,t.profile,L"High");
    const int aac[] = {96,128,160,192}, cut[] = {0,60,80,100,120,160,200};
    const int gate[] = {0,65,60,55,50,45,40,35,30,25,20}, ratio[] = {0,2,3,4,6,8};
    const int ceiling[] = {0,1,2,3,6}, duck[] = {0,3,6,9,12,15,18,24};
    numbers(h,318,t.aac,aac,ARRAYSIZE(aac),L"%d кбит/с",NULL);
    choice(h,319,0,t.mono,L"Стерео");
    choice(h,319,1,t.mono,L"Моно");
    numbers(h,320,t.highPass,cut,ARRAYSIZE(cut),L"%d Гц",L"Выкл.");
    numbers(h,321,t.gateDb,gate,ARRAYSIZE(gate),L"−%d дБ",L"Выкл.");
    numbers(h,322,t.ratio,ratio,ARRAYSIZE(ratio),L"%d:1",L"Выкл.");
    numbers(h,323,t.ceilingDb,ceiling,ARRAYSIZE(ceiling),L"−%d дБ",L"Выкл.");
    numbers(h,324,t.duckDb,duck,ARRAYSIZE(duck),L"−%d дБ",L"Выкл.");
    for (int i = -250; i <= 250; i+=10) {
        WCHAR label[20];
        StrFormat(label,L"%+d мс",i);
        choice(h,325,i,t.micMs,i ? label : L"0 мс");
    }
    SetDlgItemInt(h,330,t.fps,FALSE);
    SetDlgItemInt(h,331,t.mbps,FALSE);
    SetDlgItemInt(h,332,t.peak,FALSE);
    SetDlgItemInt(h,333,t.qp,FALSE);
}

static void tuningHint(HWND h, int id) {
    int mode = valueOf(h,312);
    EnableWindow(GetDlgItem(h,317), !valueOf(h,310));
    EnableWindow(GetDlgItem(h,313), mode != RATE_QP);
    EnableWindow(GetDlgItem(h,316), mode != RATE_QP);
    EnableWindow(GetDlgItem(h,331), mode != RATE_QP);
    EnableWindow(GetDlgItem(h,332), mode == RATE_VBR);
    EnableWindow(GetDlgItem(h,333), mode == RATE_QP);
    const WCHAR *hint = mode == RATE_QP ?
        L"CQP фиксирует квантование. Чем ниже QP (10–45), тем выше детализация. Размер файла и расход ОЗУ могут резко вырасти." :
        mode == RATE_CBR ? L"CBR поддерживает заданный битрейт. Укажите от 1 до 200 Мбит/с." :
        L"VBR меняет битрейт в зависимости от сцены. Пик должен быть не ниже среднего значения.";
    switch (id) {
    case 310: hint=L"H.264 подходит для большинства плееров. Для HEVC нужны поддержка видеокарты и совместимый плеер."; break;
    case 311: hint=L"P1 даёт минимальную нагрузку. P7 отдаёт приоритет деталям. Если игра теряет кадры, попробуйте P3 или P4."; break;
    case 313: hint=L"Два прохода улучшают распределение битрейта. Первый проход в четверть разрешения быстрее полного."; break;
    case 314: hint=L"Высота ограничена исходным разрешением. Пропорции кадра сохраняются."; break;
    case 315: hint=L"Чем чаще ключевые кадры, тем точнее начало повтора. Для игр рекомендуется 1 секунда."; break;
    case 316: hint=L"AQ перераспределяет биты между участками кадра с разной детализацией. Диапазон 1–15, по умолчанию 7."; break;
    case 317: hint=L"High лучше сжимает изображение. Для старых устройств выберите Main."; break;
    case 318: case 319: hint=L"Игра и микрофон сводятся в одну дорожку AAC. Для пространственного звука игры оставьте стерео."; break;
    case 320: hint=L"Фильтр микрофона ослабляет низкий гул. Начните с 80 Гц."; break;
    case 321: hint=L"Микрофон приглушается ниже порога. Если пропадают тихие слова, снизьте порог, например до −55 дБ."; break;
    case 322: hint=L"Компрессор смягчает громкие звуки микрофона выше −18 дБ. Начните с 2:1."; break;
    case 323: hint=L"Ограничивает пики общей громкости перед кодированием. Для громкой игры попробуйте −2 дБ."; break;
    case 324: hint=L"Снижает громкость игры, когда микрофон активен. После паузы громкость плавно восстанавливается."; break;
    case 325: hint=L"Положительное значение задерживает микрофон, отрицательное сдвигает его раньше относительно видео."; break;
    case 330: hint=L"От 15 до 144 кадров/с. Итоговая частота зависит от источника и нагрузки на видеокарту."; break;
    case 331: case 332: hint=L"Средний битрейт 1–200 Мбит/с, пик VBR до 300 Мбит/с. 50 Мбит/с занимают около 22,5 ГБ в час."; break;
    }
    SetDlgItemTextW(h,344,hint);
}

static bool applyAdvanced(HWND h) {
    Tuning t = {.codec=valueOf(h,310), .preset=valueOf(h,311), .mode=valueOf(h,312),
        .passes=valueOf(h,313), .height=valueOf(h,314), .keyMs=valueOf(h,315),
        .aq=valueOf(h,316), .profile=valueOf(h,317), .aac=valueOf(h,318), .mono=valueOf(h,319),
        .highPass=valueOf(h,320), .gateDb=valueOf(h,321), .ratio=valueOf(h,322),
        .ceilingDb=valueOf(h,323), .duckDb=valueOf(h,324), .micMs=valueOf(h,325),
        .fps=GetDlgItemInt(h,330,NULL,FALSE), .mbps=GetDlgItemInt(h,331,NULL,FALSE),
        .peak=GetDlgItemInt(h,332,NULL,FALSE), .qp=GetDlgItemInt(h,333,NULL,FALSE)};
    if (t.mode == RATE_QP && (!t.mbps || t.mbps > 200)) t.mbps = 50;
    if (t.mode != RATE_QP && (t.qp < 10 || t.qp > 45)) t.qp = 20;
    if (t.mode != RATE_VBR && (!t.peak || t.peak > 300)) t.peak = t.mbps;
    if (!validTuning(&t)) {
        SetDlgItemTextW(h,344,L"Проверьте значения. Кадров/с 15–144, битрейт 1–200, пик VBR от среднего до 300 Мбит/с, QP 10–45.");
        return false;
    }
    if (RegSetKeyValueW(HKEY_CURRENT_USER,SETTINGS,tuningKey[ring.live],REG_BINARY,&t,sizeof(t))) {
        SetDlgItemTextW(h,344,L"Не удалось сохранить параметры Windows.");
        return false;
    }
    custom[ring.live] = t;
    return true;
}

static INT_PTR CALLBACK advancedProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_INITDIALOG: {
        BOOL dark = TRUE;
        if (FAILED(DwmSetWindowAttribute(h,20,&dark,sizeof(dark)))) DwmSetWindowAttribute(h,19,&dark,sizeof(dark));
        SetWindowTextW(h,ring.live ? L"Расширенные настройки — Запись" : L"Расширенные настройки — Повтор");
        SendDlgItemMessageW(h,340,WM_SETFONT,(WPARAM)heading,FALSE);
        SendDlgItemMessageW(h,343,WM_SETFONT,(WPARAM)heading,FALSE);
        SendDlgItemMessageW(h,344,WM_SETFONT,(WPARAM)hintFont,FALSE);
        for (int i=310; i<=325; ++i) styleList(GetDlgItem(h,i));
        for (int i=330; i<=333; ++i) SendDlgItemMessageW(h,i,EM_SETLIMITTEXT,3,0);
        SetWindowSubclass(GetDlgItem(h,345),controlProc,1,0);
        SetWindowSubclass(GetDlgItem(h,IDOK),controlProc,1,0);
        SetWindowSubclass(GetDlgItem(h,IDCANCEL),controlProc,1,0);
        fillAdvanced(h,custom[ring.live].preset ? custom[ring.live] : basicTuning());
        tuningHint(h,0);
        return TRUE;
    }
    case WM_CTLCOLORDLG: return (INT_PTR)background;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        int id = GetDlgCtrlID((HWND)l);
        bool field = msg != WM_CTLCOLORSTATIC || (id>=330 && id<=333);
        SetTextColor((HDC)w, !IsWindowEnabled((HWND)l) ? MUTED : field || id==340 || id==343 ? INK : LABEL);
        SetBkColor((HDC)w,field ? PANEL : BG);
        return (INT_PTR)(field ? listBackground : background);
    }
    case WM_MEASUREITEM: ((MEASUREITEMSTRUCT*)l)->itemHeight=px(27); return TRUE;
    case WM_DRAWITEM: drawListItem((DRAWITEMSTRUCT*)l); return TRUE;
    case WM_COMMAND: {
        int id=LOWORD(w), code=HIWORD(w);
        if (id==IDCANCEL) EndDialog(h,IDCANCEL);
        else if (id==IDOK) { if (applyAdvanced(h)) EndDialog(h,IDOK); }
        else if (id==345) { fillAdvanced(h,defaults()); tuningHint(h,0); }
        else if (id>=310 && id<=325) {
            if (code==CBN_SELCHANGE || code==CBN_SETFOCUS) tuningHint(h,id);
            InvalidateRect((HWND)l,NULL,FALSE);
        } else if (id>=330 && id<=333 && code==EN_SETFOCUS) tuningHint(h,id);
        return TRUE;
    }
    case WM_CLOSE: EndDialog(h,IDCANCEL); return TRUE;
    }
    return FALSE;
}
