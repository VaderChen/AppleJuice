/* 選單資源 ID 及狀態列訊息在客體端處理，以 SendMessageW 保留子類別及重入語義。 */
typedef __WCHAR_TYPE__ ControlWChar;
IMPORT int CALL IsWindow(void *window);
IMPORT int CALL LoadStringW(void *instance, unsigned id, ControlWChar *buffer, int capacity);
IMPORT intptr_t CALL SendMessageW(void *window, unsigned message, uintptr_t wparam, intptr_t lparam);
IMPORT uint16_t CALL GetMUILanguage(void);
IMPORT uint16_t CALL GetThreadUILanguage(void);

static const ControlWChar *system_menu_help(unsigned selection, int popup) {
    enum { MENU, SIZE, MOVE, MINIMIZE, MAXIMIZE, NEXT, PREVIOUS, CLOSE, RESTORE, TASKS, HELP };
    static const ControlWChar *const messages[][5] = {
        {L"Contains commands for this window.", L"顯示視窗命令。", L"显示窗口命令。", L"ウィンドウのコマンドを表示します。", L"창 메뉴를 표시합니다."},
        {L"Changes the size of the window.", L"調整視窗大小。", L"调整窗口大小。", L"ウィンドウのサイズを変更します。", L"창 크기를 변경합니다."},
        {L"Moves the window.", L"移動視窗。", L"移动窗口。", L"ウィンドウを移動します。", L"창을 이동합니다."},
        {L"Minimizes the window.", L"將視窗最小化。", L"最小化窗口。", L"ウィンドウを最小化します。", L"창을 최소화합니다."},
        {L"Maximizes the window.", L"將視窗最大化。", L"最大化窗口。", L"ウィンドウを最大化します。", L"창을 최대화합니다."},
        {L"Switches to the next window.", L"切換至下一個視窗。", L"切换到下一个窗口。", L"次のウィンドウに切り替えます。", L"다음 창으로 전환합니다."},
        {L"Switches to the previous window.", L"切換至上一個視窗。", L"切换到上一个窗口。", L"前のウィンドウに切り替えます。", L"이전 창으로 전환합니다."},
        {L"Closes the window.", L"關閉視窗。", L"关闭窗口。", L"ウィンドウを閉じます。", L"창을 닫습니다."},
        {L"Restores the window to its previous size.", L"還原視窗大小。", L"还原窗口大小。", L"ウィンドウを元のサイズに戻します。", L"창을 이전 크기로 복원합니다."},
        {L"Switches to another task.", L"切換至其他工作。", L"切换到其他任务。", L"別のタスクに切り替えます。", L"다른 작업으로 전환합니다."},
        {L"Displays help for an item.", L"顯示項目說明。", L"显示项目帮助。", L"項目のヘルプを表示します。", L"항목의 도움말을 표시합니다."}
    };
    unsigned item = MENU;
    if (!popup) {
        switch (selection & 0xfff0U) {
        case 0xf000: item = SIZE; break;
        case 0xf010: item = MOVE; break;
        case 0xf020: item = MINIMIZE; break;
        case 0xf030: item = MAXIMIZE; break;
        case 0xf040: item = NEXT; break;
        case 0xf050: item = PREVIOUS; break;
        case 0xf060: item = CLOSE; break;
        case 0xf120: item = RESTORE; break;
        case 0xf130: item = TASKS; break;
        case 0xf180: item = HELP; break;
        default: return 0;
        }
    }
    uint16_t lang = GetMUILanguage();
    if (!lang) lang = GetThreadUILanguage();
    const unsigned primary = lang & 0x3ff;
    unsigned column = 0;
    if (primary == 4) column = (lang >> 10) == 2 || (lang >> 10) == 4 ? 2 : 1;
    else if (primary == 17) column = 3;
    else if (primary == 18) column = 4;
    return messages[item][column];
}

EXPORT void CALL MenuHelp(unsigned message, uintptr_t selection, intptr_t parent, void *main_menu,
                          void *instance, void *status, const unsigned *mapping) {
    enum { WM_MENUSELECT = 0x11f, MF_POPUP = 0x10, MF_SEPARATOR = 0x800, MF_SYSMENU = 0x2000,
           SB_SIMPLE = 0x409, SB_SETTEXTW = 0x40b, SIMPLE_BORDERLESS = 0x1ff };
    if (message != WM_MENUSELECT || !IsWindow(status)) return;
    const unsigned flags = (unsigned)(selection >> 16) & 0xffff;
    const unsigned id = (unsigned)selection & 0xffff;
    if (flags == 0xffff && !parent) {
        SendMessageW(status, SB_SIMPLE, 0, 0);
        return;
    }
    ControlWChar buffer[256];
    buffer[0] = 0;
    const ControlWChar *text = 0;
    const int popup = (flags & MF_POPUP) != 0;
    if (!(flags & MF_SEPARATOR)) {
        if ((popup && (flags & MF_SYSMENU)) || (!popup && id >= 0xf000))
            text = system_menu_help(id, popup);
        if (!text && mapping) {
            unsigned resource = 0;
            if (!popup) resource = mapping[0] + id;
            else if ((uintptr_t)parent == (uintptr_t)main_menu) resource = mapping[1] + id;
            else {
                for (const unsigned *pair = mapping + 2; pair[0] || pair[1]; pair += 2) {
                    if (pair[1] == id) { resource = pair[0]; break; }
                }
            }
            if (resource) LoadStringW(instance, resource, buffer, sizeof(buffer) / sizeof(*buffer));
        }
    }
    SendMessageW(status, SB_SETTEXTW, SIMPLE_BORDERLESS, (intptr_t)(text ? text : buffer));
    SendMessageW(status, SB_SIMPLE, 1, 0);
}
