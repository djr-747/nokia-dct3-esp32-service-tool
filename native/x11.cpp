// Linux desktop adapter. No widgets, window manager helpers or font files
// are needed. The X server supplies core fonts, including the "fixed" fallback.
#include "desktop.hpp"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <algorithm>
#include <cerrno>
#include <poll.h>
#include <thread>
#include <sstream>

namespace dct3 {
namespace {
using namespace ui;
using std::string;
static string latin1(const string& utf8) {
  string s;
  for (size_t i = 0; i < utf8.size(); i = following(utf8, i)) {
    unsigned char ch = utf8[i];
    if (ch < 128)
      s += ch;
    else if ((ch == 194 || ch == 195) && i + 1 < utf8.size())
      s += char((ch - 192) * 64 + (utf8[i + 1] & 63));
    else
      s += '?';
  }
  return s;
}
string utf8(const char* s, int len) {
  string out;
  for (int i = 0; i < len; ++i) {
    unsigned char ch = s[i];
    if (ch < 128)
      out += ch;
    else {
      out += char(192 + (ch >> 6));
      out += char(128 + (ch & 63));
    }
  }
  return out;
}
Key translate(KeySym sym) {
  if (sym >= XK_F1 && sym <= XK_F10) return Key(int(Key::F1) + int(sym - XK_F1));
  switch (sym) {
    case XK_Escape:
      return Key::Escape;
    case XK_Return:
    case XK_KP_Enter:
      return Key::Enter;
    case XK_BackSpace:
      return Key::Back;
    case XK_Delete:
      return Key::DeleteKey;
    case XK_Left:
      return Key::Left;
    case XK_Right:
      return Key::Right;
    case XK_Up:
      return Key::Up;
    case XK_Down:
      return Key::Down;
    case XK_Home:
      return Key::Home;
    case XK_End:
      return Key::End;
    case XK_Page_Up:
      return Key::PgUp;
    case XK_Page_Down:
      return Key::PgDn;
    case XK_Tab:
    case XK_ISO_Left_Tab:
      return Key::Tab;
    case XK_space:
      return Key::Space;
    default:
      return Key::Other;
  }
}
struct DisplayRef {
  Display* ptr = XOpenDisplay(nullptr);
  ~DisplayRef() {
    if (ptr) XCloseDisplay(ptr);
  }
};
struct XCanvas final : Canvas {
  Display* display;
  Window window;
  GC gc;
  Pixmap surface = 0;
  XFontStruct* fonts[5]{};
  XImage* saved = nullptr;
  int width = 0, height = 0;
  XCanvas(Display* d, Window win) : display(d), window(win), gc(XCreateGC(d, win, 0, nullptr)) {
    const char* fontNames[] = {"-*-helvetica-medium-r-normal--14-*-*-*-*-*-iso8859-1",
                               "-*-helvetica-bold-r-normal--14-*-*-*-*-*-iso8859-1",
                               "-misc-fixed-medium-r-normal--14-*-*-*-*-*-iso8859-1",
                               "-*-helvetica-bold-r-normal--18-*-*-*-*-*-iso8859-1",
                               "-*-helvetica-medium-r-normal--12-*-*-*-*-*-iso8859-1"};
    for (int i = 0; i < 5; ++i) {
      fonts[i] = XLoadQueryFont(d, fontNames[i]);
      if (!fonts[i]) fonts[i] = XLoadQueryFont(d, i == 1 || i == 3 ? "7x13bold" : "7x13");
      if (!fonts[i]) fonts[i] = XLoadQueryFont(d, "fixed");
      require(fonts[i], "No X11 core fonts");
    }
  }
  ~XCanvas() {
    if (saved) XDestroyImage(saved);
    for (auto f : fonts)
      if (f) XFreeFont(display, f);
    if (surface) XFreePixmap(display, surface);
    XFreeGC(display, gc);
  }
  void redraw(Desktop& app, bool present) {
    if (saved) {
      XDestroyImage(saved);
      saved = nullptr;
    }
    if (app.w != width || app.h != height) {
      if (surface) XFreePixmap(display, surface);
      width = app.w;
      height = app.h;
      surface = XCreatePixmap(display, window, width, height,
                              DefaultDepth(display, DefaultScreen(display)));
    }
    app.paint(*this);
    if (present) XCopyArea(display, surface, window, gc, 0, 0, width, height, 0, 0);
    XFlush(display);
    app.dirty = false;
  }
  void fill(Rect r, Color color) override {
    XSetForeground(display, gc, color);
    XFillRectangle(display, surface, gc, r.x, r.y, r.w, r.h);
  }
  void text(int x, int center, const string& s, Face face, Color ink) override {
    auto f = fonts[int(face)];
    auto t = latin1(s);
    XSetFont(display, gc, f->fid);
    XSetForeground(display, gc, ink);
    XDrawString(display, surface, gc, x, center + (f->ascent - f->descent) / 2, t.c_str(),
                int(t.size()));
  }
  int measure(const string& s, Face face) override {
    auto t = latin1(s);
    return XTextWidth(fonts[int(face)], t.c_str(), int(t.size()));
  }
  void clip(Rect r) override {
    XRectangle a{short(r.x), short(r.y), (unsigned short)r.w, (unsigned short)r.h};
    XSetClipRectangles(display, gc, 0, 0, &a, 1, Unsorted);
  }
  void unclip() override { XSetClipMask(display, gc, None); }
  Color pixel(int x, int y) override {
    if (!saved) {
      saved = XGetImage(display, surface, 0, 0, width, height, AllPlanes, ZPixmap);
      require(saved, "Cannot capture X display");
    }
    return Color(XGetPixel(saved, x, y));
  }
};
std::vector<fs::path> localFiles(const string& uris) {
  std::vector<fs::path> result;
  std::istringstream lines(uris);
  string line;
  while (std::getline(lines, line) && result.size() < 128) {
    if (line.ends_with('\r')) line.pop_back();
    if (line.starts_with("file://localhost/")) line.erase(7, 9);
    if (!line.starts_with("file:///")) continue;
    string path;
    bool valid = true;
    for (size_t i = 7; i < line.size(); ++i) {
      if (line[i] == '%' && i + 2 < line.size()) {
        char c;
        try {
          c = char(number(line.substr(i + 1, 2), 16));
        } catch (const Error&) {
          valid = false;
          break;
        }
        if (!c) {
          valid = false;
          break;
        }
        path += c;
        i += 2;
      } else
        path += line[i];
    }
    if (valid) result.emplace_back(path);
  }
  return result;
}
struct Transfer {
  Display* d;
  Window w;
  Atom atom(const char* name) { return XInternAtom(d, name, False); }
  Atom clipboard = atom("CLIPBOARD"), format = atom("UTF8_STRING"), property = atom("DCT3_PASTE"),
       targets = atom("TARGETS"), aware = atom("XdndAware"), pos = atom("XdndPosition"),
       drop = atom("XdndDrop"), event = atom("XdndStatus"), data = atom("XdndSelection"),
       finished = atom("XdndFinished"), action = atom("XdndActionCopy"),
       files = atom("text/uri-list");
  string owned;
  Window source = 0;
  Transfer(Display* display, Window win) : d(display), w(win) {
    unsigned long version = 5;
    XChangeProperty(d, w, aware, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<unsigned char*>(&version), 1);
  }
  void copy(Desktop& app) {
    owned = app.copyText();
    XSetSelectionOwner(d, clipboard, w, CurrentTime);
  }
  void paste() { XConvertSelection(d, clipboard, format, property, w, CurrentTime); }
  void provide(XSelectionRequestEvent& request) {
    XEvent reply{};
    auto& item = reply.xselection;
    item.type = SelectionNotify;
    item.display = d;
    item.requestor = request.requestor;
    item.target = request.target;
    item.time = request.time;
    item.selection = request.selection;
    item.property = request.property ? request.property : request.target;
    if (item.target == targets) {
      Atom supported[] = {format, XA_STRING, targets};
      XChangeProperty(d, item.requestor, item.property, XA_ATOM, 32, PropModeReplace,
                      reinterpret_cast<unsigned char*>(supported), 3);
    } else if (item.target == format || item.target == XA_STRING) {
      auto s = item.target == format ? owned : latin1(owned);
      // Keep each property request below the X server's request limit.
      size_t chunk = (XMaxRequestSize(d) - 16) * 4;
      size_t pos = 0;
      do {
        auto n = std::min(chunk, s.size() - pos);
        XChangeProperty(d, item.requestor, item.property, item.target, 8,
                        pos ? PropModeAppend : PropModeReplace,
                        reinterpret_cast<const unsigned char*>(s.data() + pos), int(n));
        pos += n;
      } while (pos < s.size());
    } else
      item.property = None;
    XSendEvent(d, item.requestor, False, 0, &reply);
  }
  void send(Atom type, long ok) {
    XEvent e{};
    auto& a = e.xclient;
    a.type = ClientMessage;
    a.display = d;
    a.window = source;
    a.format = 32;
    a.message_type = type;
    a.data.l[0] = w;
    a.data.l[1] = ok;
    a.data.l[type == event ? 4 : 2] = action;
    if (source) XSendEvent(d, source, False, NoEventMask, &e);
  }
  void client(const XClientMessageEvent& e) {
    if (e.message_type == pos) {
      source = Window(e.data.l[0]);
      send(event, 1);
    }
    if (e.message_type == drop) {
      source = Window(e.data.l[0]);
      XConvertSelection(d, data, files, property, w, Time(e.data.l[2]));
    }
  }
  void accept(Desktop& app, const XSelectionEvent& e) {
    Atom type;
    int bits;
    unsigned long count, after;
    unsigned char* buf = nullptr;
    bool ok = false;
    if (e.property == property &&
        XGetWindowProperty(d, w, property, 0, 65536, True, AnyPropertyType, &type, &bits, &count,
                           &after, &buf) == Success &&
        bits == 8 && !after && buf) {
      string received(reinterpret_cast<char*>(buf), count);
      if (e.selection == data && type == files) {
        app.drop(localFiles(received));
        ok = true;
      } else if (e.selection == clipboard && type == format)
        app.paste(received);
    }
    if (buf) XFree(buf);
    if (e.selection == data) {
      send(finished, ok);
      source = 0;
    }
  }
};
}  // namespace
int desktop(const Options& opt) {
  DisplayRef server;
  auto* d = server.ptr;
  require(d, "Cannot open X11 display. Use dct3 --help for the CLI.");
  int screen = DefaultScreen(d);
  require(DefaultDepth(d, screen) >= 24, "The desktop requires a TrueColor display");
  ui::Desktop app(opt);
  Window win = XCreateSimpleWindow(d, RootWindow(d, screen), 50, 50, app.w, app.h, 0, 0, 0xc0c0c0);
  XStoreName(d, win, Version);
  XClassHint hint{const_cast<char*>("dct3"), const_cast<char*>("DCT3Flasher")};
  XSetClassHint(d, win, &hint);
  XSizeHints constraints{};
  constraints.flags = PMinSize;
  constraints.min_width = ui::MinW;
  constraints.min_height = ui::MinH;
  XSetWMNormalHints(d, win, &constraints);
  Atom close = XInternAtom(d, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(d, win, &close, 1);
  XSelectInput(d, win,
               ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask |
                   PointerMotionMask | StructureNotifyMask);
  Transfer clipboard(d, win);
  app.copySelection = [&] { clipboard.copy(app); };
  app.requestPaste = [&] { clipboard.paste(); };
  XCanvas canvas(d, win);
  if (!opt.snapshot.empty()) {
    while (app.busy) {
      app.tick();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    canvas.redraw(app, false);
    canvas.capture(opt.snapshot, app.w, app.h);
    return 0;
  }
  XMapWindow(d, win);
  Time lastClick = 0;
  int lastX = -10, lastY = -10;
  while (!app.close) {
    app.tick();
    if (app.dirty) canvas.redraw(app, true);
    if (!XPending(d)) {
      pollfd fd{ConnectionNumber(d), POLLIN, 0};
      if (poll(&fd, 1, app.busy || app.pendingSubmenu >= 0 ? 25 : -1) < 0 && errno != EINTR)
        throw Error("X11 event wait failed");
      continue;
    }
    XEvent e{};
    XNextEvent(d, &e);
    switch (e.type) {
      case Expose:
        app.dirty = true;
        break;
      case ConfigureNotify:
        app.resize(std::max(MinW, e.xconfigure.width), std::max(MinH, e.xconfigure.height));
        break;
      case ClientMessage:
        if (Atom(e.xclient.data.l[0]) == close)
          app.quit();
        else
          clipboard.client(e.xclient);
        break;
      case SelectionRequest:
        clipboard.provide(e.xselectionrequest);
        break;
      case SelectionNotify:
        clipboard.accept(app, e.xselection);
        break;
      case MotionNotify:
        app.mouse(canvas, e.xmotion.x, e.xmotion.y);
        break;
      case ButtonPress: {
        auto& b = e.xbutton;
        if (b.button == Button1) {
          bool twice =
              b.time - lastClick < 350 && std::abs(b.x - lastX) < 4 && std::abs(b.y - lastY) < 4;
          app.press(canvas, b.x, b.y, twice);
          lastClick = twice ? 0 : b.time;
          lastX = b.x;
          lastY = b.y;
        } else if (b.button == Button3)
          app.context(canvas, b.x, b.y);
        else if (b.button == Button4 || b.button == Button5)
          app.wheel(b.button == Button4 ? -1 : 1);
        break;
      }
      case ButtonRelease:
        if (e.xbutton.button == Button1) app.release(canvas, e.xbutton.x, e.xbutton.y);
        break;
      case KeyPress: {
        auto& key = e.xkey;
        char buf[64] = {};
        KeySym sym;
        int n = XLookupString(&key, buf, sizeof buf, &sym, nullptr);
        bool ctrl = key.state & ControlMask, shift = key.state & ShiftMask,
             alt = key.state & Mod1Mask;
        string typed = utf8(buf, n);
        if (ctrl && sym >= XK_A && sym <= XK_Z) sym += XK_a - XK_A;
        if (ctrl && sym >= XK_a && sym <= XK_z) typed = char(sym);
        if (ctrl && (sym == XK_c || sym == XK_Insert))
          app.clipboard(ClipboardAction::Copy);
        else if ((ctrl && sym == XK_v) || (shift && sym == XK_Insert))
          app.clipboard(ClipboardAction::Paste);
        else if (ctrl && sym == XK_a)
          app.clipboard(ClipboardAction::SelectAll);
        else {
          auto k = translate(sym);
          if (k != Key::Other && k != Key::Space) typed.clear();
          app.key(k, typed, ctrl, shift, alt);
        }
        break;
      }
    }
  }
  return 0;
}
}  // namespace dct3
