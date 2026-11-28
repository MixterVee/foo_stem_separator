#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../helpers/foobar2000+atl.h"
#include "../helpers/BumpableElem.h"
#include <stdexcept>
#include <commctrl.h>
#include <algorithm>
#include <string>
#include "stem_mode.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")

// Native Default User Interface element. All commands stay in Foobar's GUI
// thread and use the same atomics as the existing Stem Blend context menu.
// No playback-control, DSP reconfiguration, cache or cross-process calls.
namespace {
constexpr GUID mixer_guid = {0x23865a93,0x1ef5,0x4e09,{0xb0,0x86,0xb4,0x69,0xd6,0x23,0x14,0x38}};
constexpr int slider_id = 100;
constexpr int preset_first = 101;
constexpr int levels[] = {0,25,100};
constexpr const wchar_t* names[] = {L"Instrumental",L"Sing along",L"Full vocals"};

class karaoke_mixer_window : public ui_element_instance, public CWindowImpl<karaoke_mixer_window> {
public:
    DECLARE_WND_CLASS_EX(L"{23865A93-1EF5-4E09-B086-B469D6231438}", CS_HREDRAW | CS_VREDRAW, -1)
    karaoke_mixer_window(ui_element_config::ptr config, ui_element_instance_callback_ptr callback)
        : m_config(config), m_callback(callback) {}
    ~karaoke_mixer_window() { if (m_hWnd && ::IsWindow(m_hWnd)) DestroyWindow(); }
    void initialize_window(HWND parent) {
        if (!Create(parent)) throw std::runtime_error("Unable to create Karaoke Mixer");
    }
    HWND get_wnd() override { return m_hWnd; }
    void set_configuration(ui_element_config::ptr config) override { m_config = config; }
    ui_element_config::ptr get_configuration() override { return m_config; }
    static GUID g_get_guid() { return mixer_guid; }
    static GUID g_get_subclass() { return ui_element_subclass_dsp; }
    static void g_get_name(pfc::string_base& out) { out = "Stem Separator - Karaoke Mixer"; }
    static const char* g_get_description() { return "Native vocal-level slider and karaoke presets; requires Stem Separator in Active DSPs."; }
    static ui_element_config::ptr g_get_default_configuration() { return ui_element_config::g_create_empty(g_get_guid()); }
    ui_element_min_max_info get_min_max_info() override {
        ui_element_min_max_info info;
        info.m_min_width = scale(320); info.m_min_height = scale(120);
        return info;
    }
    void set_default_focus() override { if (m_slider) ::SetFocus(m_slider); }
    void notify(const GUID& what, t_size, const void*, t_size) override {
        if (what == ui_element_notify_colors_changed || what == ui_element_notify_font_changed ||
            what == ui_element_notify_edit_mode_changed) {
            if (m_hWnd) { sync(); redraw(); }
        }
    }

    BEGIN_MSG_MAP(karaoke_mixer_window)
        MESSAGE_HANDLER(WM_CREATE, on_create)
        MESSAGE_HANDLER(WM_DESTROY, on_destroy)
        MESSAGE_HANDLER(WM_SIZE, on_size)
        // WM_DPICHANGED_AFTERPARENT (0x02E3) is gated by the SDK target macros.
        MESSAGE_HANDLER(0x02E3, on_dpi)
        MESSAGE_HANDLER(WM_HSCROLL, on_scroll)
        MESSAGE_HANDLER(WM_COMMAND, on_command)
        MESSAGE_HANDLER(WM_TIMER, on_timer)
        MESSAGE_HANDLER(WM_PAINT, on_paint)
        MESSAGE_HANDLER(WM_ERASEBKGND, on_erase)
        MESSAGE_HANDLER(WM_DRAWITEM, on_draw_button)
        MESSAGE_HANDLER(WM_NOTIFY, on_notify)
    END_MSG_MAP()

private:
    ui_element_config::ptr m_config;
protected:
    const ui_element_instance_callback_ptr m_callback;
private:
    HWND m_slider = nullptr;
    HWND m_buttons[3]{};
    int m_vocal = -1, m_music = -1, m_mode = -1;
    bool m_edit = false;

    int scale(int n) const {
        using dpi_fn = UINT (WINAPI*)(HWND);
        static auto get_dpi = reinterpret_cast<dpi_fn>(::GetProcAddress(::GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        const UINT dpi = get_dpi && m_hWnd ? get_dpi(m_hWnd) : 96;
        return ::MulDiv(n, dpi ? dpi : 96, 96);
    }
    COLORREF color(const GUID& id) const { return m_callback->query_std_color(id); }
    COLORREF bg() const { return color(ui_color_background); }
    COLORREF fg() const { return color(ui_color_text); }
    COLORREF accent() const { return color(ui_color_highlight); }
    static COLORREF mix(COLORREF a, COLORREF b, unsigned p) {
        return RGB((GetRValue(a)*(100-p)+GetRValue(b)*p)/100,
                   (GetGValue(a)*(100-p)+GetGValue(b)*p)/100,
                   (GetBValue(a)*(100-p)+GetBValue(b)*p)/100);
    }
    static void fill(HDC dc, const RECT& r, COLORREF c) {
        HBRUSH brush = ::CreateSolidBrush(c);
        if (brush) { ::FillRect(dc,&r,brush); ::DeleteObject(brush); }
    }
    void text(HDC dc, const wchar_t* value, RECT r, UINT flags, COLORREF c) const {
        HFONT font = (HFONT)m_callback->query_font_ex(ui_font_default);
        if (!font) font = (HFONT)::GetStockObject(DEFAULT_GUI_FONT);
        HGDIOBJ old = ::SelectObject(dc,font);
        ::SetBkMode(dc,TRANSPARENT); ::SetTextColor(dc,c);
        ::DrawTextW(dc,value,-1,&r,flags|DT_NOPREFIX|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
        if (old) ::SelectObject(dc,old);
    }
    bool selected(int n) const {
        return m_mode == static_cast<int>(stemmode::mode::blend) && m_music == 100 && m_vocal == n;
    }
    void redraw() {
        ::InvalidateRect(m_hWnd,nullptr,FALSE);
        if (m_slider) ::InvalidateRect(m_slider,nullptr,FALSE);
        for (HWND b : m_buttons) if (b) ::InvalidateRect(b,nullptr,FALSE);
    }
    void sync() {
        const auto mode = stemmode::get();
        const int vocal = mode == stemmode::mode::instrumental ? 0 :
            mode == stemmode::mode::blend ? stemmode::vocal_percent() : 100;
        const int music = mode == stemmode::mode::vocals ? 0 :
            mode == stemmode::mode::blend ? stemmode::instrumental_percent() : 100;
        const bool edit = m_callback->is_edit_mode_enabled();
        if (m_vocal == vocal && m_music == music && m_mode == static_cast<int>(mode) && m_edit == edit) return;
        m_vocal = vocal; m_music = music; m_mode = static_cast<int>(mode); m_edit = edit;
        if (m_slider) {
            if (::SendMessageW(m_slider,TBM_GETPOS,0,0) != vocal)
                ::SendMessageW(m_slider,TBM_SETPOS,TRUE,vocal);
            ::EnableWindow(m_slider,!edit);
        }
        for (HWND b : m_buttons) if (b) ::EnableWindow(b,!edit);
        redraw();
    }
    void apply(int value) {
        if (m_callback->is_edit_mode_enabled()) return;
        value = std::clamp(value,0,100);
        // Deliberately retain Blend even at 0/100: dragging only changes gains,
        // never repeatedly toggles the DSP's Original/Instrumental render path.
        if (stemmode::get() != stemmode::mode::blend || stemmode::instrumental_percent() != 100 ||
            stemmode::vocal_percent() != value) {
            stemmode::set_instrumental_percent(100);
            stemmode::set_vocal_percent(value);
            stemmode::set(stemmode::mode::blend);
        }
        sync();
    }
    void layout() {
        RECT r{}; ::GetClientRect(m_hWnd,&r);
        const int pad = scale(10), gap = scale(6), w = (std::max)(0,static_cast<int>(r.right)-2*pad);
        if (m_slider) ::MoveWindow(m_slider,pad,scale(29),w,scale(31),TRUE);
        const int bw = (std::max)(0,(w-2*gap)/3);
        for (int i=0;i<3;++i) if (m_buttons[i])
            ::MoveWindow(m_buttons[i],pad+i*(bw+gap),scale(64),i==2 ? (std::max)(0,w-2*(bw+gap)) : bw,scale(28),TRUE);
    }
    LRESULT on_create(UINT,WPARAM,LPARAM,BOOL&) {
        INITCOMMONCONTROLSEX ic{sizeof(ic),ICC_BAR_CLASSES};
        if (!::InitCommonControlsEx(&ic)) return -1;
        const auto hinst = ::GetModuleHandleW(nullptr);
        m_slider = ::CreateWindowExW(0,TRACKBAR_CLASSW,L"Original singer volume",
            WS_CHILD|WS_VISIBLE|WS_TABSTOP|TBS_HORZ|TBS_NOTICKS,
            0,0,0,0,m_hWnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(slider_id)),hinst,nullptr);
        if (!m_slider) return -1;
        ::SendMessageW(m_slider,TBM_SETRANGE,TRUE,MAKELPARAM(0,100));
        ::SendMessageW(m_slider,TBM_SETLINESIZE,0,1);
        ::SendMessageW(m_slider,TBM_SETPAGESIZE,0,5);
        for (int i=0;i<3;++i) {
            m_buttons[i] = ::CreateWindowExW(0,L"BUTTON",names[i],WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,
                0,0,0,0,m_hWnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(preset_first+i)),hinst,nullptr);
            if (!m_buttons[i]) return -1;
        }
        sync(); layout(); ::SetTimer(m_hWnd,1,200,nullptr);
        return 0;
    }
    LRESULT on_destroy(UINT,WPARAM,LPARAM,BOOL& handled) {
        ::KillTimer(m_hWnd,1); m_slider=nullptr; for(auto& b:m_buttons) b=nullptr;
        handled=FALSE; return 0;
    }
    LRESULT on_size(UINT,WPARAM,LPARAM,BOOL&) { layout(); return 0; }
    LRESULT on_dpi(UINT,WPARAM,LPARAM,BOOL&) { layout(); redraw(); m_callback->on_min_max_info_change(); return 0; }
    LRESULT on_timer(UINT,WPARAM w,LPARAM,BOOL&) { if(w==1) sync(); return 0; }
    LRESULT on_scroll(UINT,WPARAM,LPARAM l,BOOL& handled) {
        if (reinterpret_cast<HWND>(l) != m_slider) { handled=FALSE; return 0; }
        apply(static_cast<int>(::SendMessageW(m_slider,TBM_GETPOS,0,0))); return 0;
    }
    LRESULT on_command(UINT,WPARAM w,LPARAM,BOOL& handled) {
        int id=LOWORD(w);
        if (HIWORD(w)==BN_CLICKED && id>=preset_first && id<preset_first+3) { apply(levels[id-preset_first]); return 0; }
        handled=FALSE; return 0;
    }
    LRESULT on_erase(UINT,WPARAM,LPARAM,BOOL&) { return 1; }
    LRESULT on_paint(UINT,WPARAM,LPARAM,BOOL&) {
        PAINTSTRUCT ps{}; HDC dc=::BeginPaint(m_hWnd,&ps);
        RECT r{}; ::GetClientRect(m_hWnd,&r); fill(dc,r,bg());
        const int pad=scale(10);
        RECT top{pad,scale(3),r.right-pad,scale(29)};
        std::wstring label=L"Original singer   "+std::to_wstring((std::max)(0,m_vocal))+L"%";
        text(dc,label.c_str(),top,DT_LEFT,fg());
        RECT foot{pad,scale(94),r.right-pad,scale(119)};
        std::wstring status = L"Backing music: "+std::to_wstring((std::max)(0,m_music))+L"%";
        if (m_mode != static_cast<int>(stemmode::mode::blend)) {
            status += m_mode==0 ? L"  |  Original mode" : m_mode==1 ? L"  |  Vocals only" : L"  |  Instrumental mode";
        }
        if (m_edit) status=L"Exit layout editing to adjust vocals";
        text(dc,status.c_str(),foot,DT_LEFT,mix(fg(),bg(),24));
        ::EndPaint(m_hWnd,&ps); return 0;
    }
    LRESULT on_draw_button(UINT,WPARAM,LPARAM l,BOOL& handled) {
        auto* d=reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if (!d || d->CtlID<preset_first || d->CtlID>=preset_first+3) { handled=FALSE; return 0; }
        const int i=d->CtlID-preset_first;
        const bool active=selected(levels[i]);
        COLORREF surface=active?mix(bg(),accent(),25):mix(bg(),fg(),9);
        if (d->itemState & ODS_SELECTED) surface=mix(surface,fg(),12);
        fill(d->hDC,d->rcItem,surface);
        HBRUSH border=::CreateSolidBrush(active?accent():mix(bg(),fg(),26));
        if(border){::FrameRect(d->hDC,&d->rcItem,border);::DeleteObject(border);}
        RECT inner=d->rcItem; ::InflateRect(&inner,-scale(3),-scale(2));
        text(d->hDC,names[i],inner,DT_CENTER,(d->itemState&ODS_DISABLED)?mix(fg(),bg(),55):fg());
        if(d->itemState&ODS_FOCUS) ::DrawFocusRect(d->hDC,&inner);
        return TRUE;
    }
    LRESULT on_notify(UINT,WPARAM,LPARAM l,BOOL& handled) {
        auto* header=reinterpret_cast<NMHDR*>(l);
        if (!header || header->hwndFrom!=m_slider || header->code!=NM_CUSTOMDRAW) { handled=FALSE; return 0; }
        auto* draw=reinterpret_cast<NMCUSTOMDRAW*>(l);
        if(draw->dwDrawStage!=CDDS_PREPAINT) return CDRF_DODEFAULT;
        RECT r{},thumb{},channel{}; ::GetClientRect(m_slider,&r);
        ::SendMessageW(m_slider,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
        ::SendMessageW(m_slider,TBM_GETCHANNELRECT,0,reinterpret_cast<LPARAM>(&channel));
        fill(draw->hdc,r,bg());
        const int x=(thumb.left+thumb.right)/2,y=(r.top+r.bottom)/2;
        RECT rail{channel.left,y-scale(2),channel.right,y+scale(2)};
        fill(draw->hdc,rail,mix(bg(),fg(),25));
        RECT played=rail; played.right=std::clamp(static_cast<LONG>(x),rail.left,rail.right);
        fill(draw->hdc,played,accent());
        const int radius=scale(8);
        HBRUSH brush=::CreateSolidBrush(m_edit?mix(bg(),fg(),40):accent());
        HGDIOBJ oldBrush=::SelectObject(draw->hdc,brush),oldPen=::SelectObject(draw->hdc,::GetStockObject(NULL_PEN));
        ::Ellipse(draw->hdc,x-radius,y-radius,x+radius+1,y+radius+1);
        ::SelectObject(draw->hdc,oldPen); ::SelectObject(draw->hdc,oldBrush); ::DeleteObject(brush);
        if(::GetFocus()==m_slider) { ::InflateRect(&r,-1,-1); ::DrawFocusRect(draw->hdc,&r); }
        return CDRF_SKIPDEFAULT;
    }
};

class karaoke_mixer_element : public ui_element_impl_withpopup<karaoke_mixer_window> {};
static service_factory_single_t<karaoke_mixer_element> mixer_factory;
} // namespace
