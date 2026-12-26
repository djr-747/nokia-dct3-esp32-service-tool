#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "desktop.hpp"
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <thread>
#include <cstring>

namespace dct3 {
namespace {
using namespace ui;
using std::string;
using std::wstring;
wstring utf16(const string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  wstring result(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), result.data(), n);
  return result;
}
string utf8(const wstring& s) {
  if (s.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0, nullptr, nullptr);
  string result(n, 0);
  WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), result.data(), n, nullptr, nullptr);
  return result;
}
COLORREF rgb(Color c) { return RGB(c >> 16, c >> 8, c); }
struct GdiCanvas final : Canvas {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP image = nullptr;
  HGDIOBJ original = nullptr, oldFont = nullptr;
  HFONT fonts[5]{};
  uint32_t* pixels = nullptr;
  int width = 0, height = 0;
  GdiCanvas() {
    require(dc, "Cannot open a drawing context");
    SetBkMode(dc, TRANSPARENT);
    for (int i = 0; i < 5; ++i) {
      Face f = Face(i);
      int h = f == Face::Large ? 18 : f == Face::Small ? 11 : f == Face::Fixed ? 14 : 13;
      fonts[i] = CreateFontW(
          -h, 0, 0, 0, (f == Face::Bold || f == Face::Large) ? FW_BOLD : FW_NORMAL, 0, 0, 0,
          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
          f == Face::Fixed ? FIXED_PITCH | FF_MODERN : DEFAULT_PITCH,
          f == Face::Fixed ? L"Courier New" : L"Tahoma");
    }
    oldFont = SelectObject(dc, fonts[0]);
  }
  ~GdiCanvas() {
    if (original) SelectObject(dc, original);
    if (oldFont) SelectObject(dc, oldFont);
    for (auto f : fonts)
      if (f) DeleteObject(f);
    if (image) DeleteObject(image);
    DeleteDC(dc);
  }
  void render(Desktop& app) {
    if (width != app.w || height != app.h) {
      BITMAPINFO info{};
      auto& h = info.bmiHeader;
      h.biSize = sizeof h;
      h.biWidth = app.w;
      h.biHeight = -app.h;
      h.biPlanes = 1;
      h.biBitCount = 32;
      h.biCompression = BI_RGB;
      void* data = nullptr;
      auto next = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
      require(next && data, "Cannot allocate the window bitmap");
      auto old = SelectObject(dc, next);
      if (!original) original = old;
      if (image) DeleteObject(image);
      image = next;
      pixels = static_cast<uint32_t*>(data);
      width = app.w;
      height = app.h;
    }
    app.paint(*this);
    app.dirty = false;
  }
  void fill(Rect r, Color color) override {
    RECT box{r.x, r.y, r.x + r.w, r.y + r.h};
    SetDCBrushColor(dc, rgb(color));
    FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
  }
  void text(int x, int center, const string& text, Face face, Color color) override {
    SelectObject(dc, fonts[int(face)]);
    SetTextColor(dc, rgb(color));
    auto s = utf16(text);
    TEXTMETRICW metric{};
    GetTextMetricsW(dc, &metric);
    TextOutW(dc, x, center - metric.tmHeight / 2, s.data(), int(s.size()));
  }
  int measure(const string& text, Face face) override {
    SelectObject(dc, fonts[int(face)]);
    auto s = utf16(text);
    SIZE metrics{};
    GetTextExtentPoint32W(dc, s.data(), int(s.size()), &metrics);
    return metrics.cx;
  }
  void clip(Rect r) override { IntersectClipRect(dc, r.x, r.y, r.x + r.w, r.y + r.h); }
  void unclip() override { SelectClipRgn(dc, nullptr); }
  Color pixel(int x, int y) override {
    if (!x && !y) GdiFlush();
    return pixels[y * width + x] & 0xffffff;
  }
};
Key translate(WPARAM key) {
  if (key >= VK_F1 && key <= VK_F10) return Key(int(Key::F1) + int(key - VK_F1));
  switch (key) {
    case VK_ESCAPE:
      return Key::Escape;
    case VK_RETURN:
      return Key::Enter;
    case VK_BACK:
      return Key::Back;
    case VK_DELETE:
      return Key::DeleteKey;
    case VK_LEFT:
      return Key::Left;
    case VK_RIGHT:
      return Key::Right;
    case VK_UP:
      return Key::Up;
    case VK_DOWN:
      return Key::Down;
    case VK_HOME:
      return Key::Home;
    case VK_END:
      return Key::End;
    case VK_PRIOR:
      return Key::PgUp;
    case VK_NEXT:
      return Key::PgDn;
    case VK_TAB:
      return Key::Tab;
    default:
      return Key::Other;
  }
}
void copy(HWND window, Desktop& app) {
  auto lines = app.copyText();
  std::string clipboard;
  for (char ch : lines) {
    if (ch == '\n' && (clipboard.empty() || clipboard.back() != '\r')) clipboard += '\r';
    clipboard += ch;
  }
  auto text = utf16(clipboard);
  if (!OpenClipboard(window)) return;
  size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (data) {
    if (auto target = GlobalLock(data)) {
      std::memcpy(target, text.c_str(), bytes);
      GlobalUnlock(data);
      EmptyClipboard();
      if (SetClipboardData(CF_UNICODETEXT, data)) data = nullptr;
    }
    if (data) GlobalFree(data);
  }
  CloseClipboard();
}
void paste(HWND window, Desktop& app) {
  if (!OpenClipboard(window)) return;
  if (auto data = GetClipboardData(CF_UNICODETEXT)) {
    if (auto text = static_cast<const wchar_t*>(GlobalLock(data))) {
      const auto size = std::min<size_t>(GlobalSize(data) / sizeof(wchar_t), 256 * 1024);
      const auto end = std::find(text, text + size, L'\0');
      if (end != text + size) app.paste(utf8(wstring(text, end)));
      GlobalUnlock(data);
    }
  }
  CloseClipboard();
}
struct AppWindow {
  Desktop app;
  GdiCanvas screen;
  wchar_t surrogate = 0;
  explicit AppWindow(const Options& o) : app(o) {}
  static constexpr DWORD style = WS_OVERLAPPEDWINDOW;
  static RECT size(int w, int h) {
    RECT rect{0, 0, w, h};
    AdjustWindowRect(&rect, style, FALSE);
    return rect;
  }
  static LRESULT CALLBACK dispatch(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto self = reinterpret_cast<AppWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = static_cast<AppWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    try {
      return self->message(hwnd, msg, wp, lp);
    } catch (const std::exception& e) {
      MessageBoxW(hwnd, utf16(e.what()).c_str(), L"DCT3 Flasher", MB_ICONERROR | MB_OK);
      self->app.quit();
      if (self->app.close) PostQuitMessage(1);
      return 0;
    }
  }
  LRESULT message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
      case WM_CREATE:
        app.copySelection = [this, hwnd] { copy(hwnd, app); };
        app.requestPaste = [this, hwnd] { paste(hwnd, app); };
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, 1, 30, nullptr);
        break;
      case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lp);
        auto r = size(MinW, MinH);
        info->ptMinTrackSize = {r.right - r.left, r.bottom - r.top};
        return 0;
      }
      case WM_SIZE:
        if (wp != SIZE_MINIMIZED)
          app.resize(std::max(int(LOWORD(lp)), MinW), std::max(int(HIWORD(lp)), MinH));
        break;
      case WM_ERASEBKGND:
        return 1;
      case WM_PAINT: {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(hwnd, &ps);
        if (app.dirty || !screen.image) screen.render(app);
        BitBlt(dc, 0, 0, app.w, app.h, screen.dc, 0, 0, SRCCOPY);
        EndPaint(hwnd, &ps);
        return 0;
      }
      case WM_TIMER:
        app.tick();
        break;
      case WM_MOUSEMOVE:
        app.mouse(screen, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        break;
      case WM_RBUTTONDOWN:
        app.context(screen, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        break;
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK:
        SetCapture(hwnd);
        app.press(screen, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), msg == WM_LBUTTONDBLCLK);
        break;
      case WM_LBUTTONUP:
        ReleaseCapture();
        app.release(screen, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        break;
      case WM_MOUSEWHEEL:
        app.wheel(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1);
        break;
      case WM_DROPFILES: {
        auto drop = reinterpret_cast<HDROP>(wp);
        auto count = std::min(128u, DragQueryFileW(drop, 0xffffffff, nullptr, 0));
        std::vector<fs::path> files;
        for (unsigned i = 0; i < count; ++i) {
          auto n = DragQueryFileW(drop, i, nullptr, 0);
          wstring name(n + 1, 0);
          DragQueryFileW(drop, i, name.data(), n + 1);
          name.resize(n);
          files.emplace_back(name);
        }
        DragFinish(drop);
        app.drop(std::move(files));
        break;
      }
      case WM_SYSKEYDOWN:
        if (wp == VK_F10) {
          app.key(Key::F10);
          break;
        }
        if (wp >= 'A' && wp <= 'Z') {
          app.key(Key::Other, string(1, char(wp)), false, false, true);
          break;
        }
        if (wp == VK_LEFT) {
          app.key(Key::Left, "", false, false, true);
          break;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
      case WM_KEYDOWN: {
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0,
             shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (ctrl && (wp == 'C' || wp == VK_INSERT))
          app.clipboard(ClipboardAction::Copy);
        else if ((ctrl && wp == 'V') || (shift && wp == VK_INSERT))
          app.clipboard(ClipboardAction::Paste);
        else if (ctrl && wp == 'A')
          app.clipboard(ClipboardAction::SelectAll);
        else if (ctrl && wp >= 'A' && wp <= 'Z')
          app.key(Key::Other, string(1, char(wp)), true, shift);
        else if (auto k = translate(wp); k != Key::Other)
          app.key(k, "", ctrl, shift);
        break;
      }
      case WM_CHAR: {
        if (wp < 32 || wp == 127) break;
        if (wp >= 0xd800 && wp <= 0xdbff) {
          surrogate = wchar_t(wp);
          break;
        }
        wstring text;
        if (surrogate && wp >= 0xdc00 && wp <= 0xdfff) text += surrogate;
        surrogate = 0;
        text += wchar_t(wp);
        app.key(wp == ' ' ? Key::Space : Key::Other, utf8(text));
        break;
      }
      case WM_CLOSE:
        app.quit();
        break;
      case WM_DESTROY:
        KillTimer(hwnd, 1);
        PostQuitMessage(0);
        return 0;
      default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (app.close)
      DestroyWindow(hwnd);
    else if (app.dirty)
      InvalidateRect(hwnd, nullptr, FALSE);
    return 0;
  }
};
}  // namespace
int desktop(const Options& opt) {
  AppWindow window(opt);
  auto& app = window.app;
  if (!opt.snapshot.empty()) {
    while (app.busy) {
      app.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    window.screen.render(app);
    window.screen.capture(opt.snapshot, app.w, app.h);
    return 0;
  }
  WNDCLASSW wc{};
  wc.style = CS_DBLCLKS;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpfnWndProc = AppWindow::dispatch;
  wc.lpszClassName = L"DCT3Flasher";
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  require(RegisterClassW(&wc) != 0, "Cannot register the desktop window");
  auto r = AppWindow::size(app.w, app.h);
  auto hwnd = CreateWindowExW(0, wc.lpszClassName, utf16(Version).c_str(), AppWindow::style,
                              CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
                              nullptr, nullptr, wc.hInstance, &window);
  require(hwnd, "Cannot create the desktop window");
  ShowWindow(hwnd, SW_SHOWNORMAL);
  UpdateWindow(hwnd);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  return int(message.wParam);
}
}  // namespace dct3
