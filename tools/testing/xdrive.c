// xdrive: replays input through XTest, for testing the X11 backend without a
// person. Talks to $DISPLAY; works on X servers and on XWayland (keyboard;
// XWayland routes pointer events by the compositor's pointer, which XTest
// can't move).
//
//   out/tools/xdrive key a  down Shift_L key Escape up Shift_L  move 100 200  click 1  sleep 500
//
//   key NAME | down NAME | up NAME    keysym names: a, Escape, Shift_L, F5 ...
//   tap NAME N                        N presses in one burst (one frame): tests per-frame press counts
//   move X Y | rel DX DY              pointer, root coordinates / relative
//   click B | press B | release B     1 left, 2 middle, 3 right, 4/5 wheel, 8/9 back/forward
//   sleep MS
//   drop TITLE PATH                   drag PATH (a file) onto the window whose title contains TITLE: plays an
//                                     XDND source (version 5), so drops can be tested without a person.
//                                     XDRIVE_DROP_LIKE_HYPRLAND=1 acts like Hyprland's XWayland bridge: the
//                                     types only in an XdndTypeList property, and the first 3 data requests
//                                     refused (it serves drag data only to a focused X window)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void nap(long ms);

// The first window, depth first from w, whose WM_NAME contains title.
static Window find_window(Display *d, Window w, const char *title) {
  char *name = NULL;
  if (XFetchName(d, w, &name) && name) {
    int hit = strstr(name, title) != NULL;
    XFree(name);
    if (hit) return w;
  }
  Window root, parent, *kids = NULL;
  unsigned n = 0;
  Window found = None;
  if (XQueryTree(d, w, &root, &parent, &kids, &n)) {
    for (unsigned i = 0; i < n && !found; i++) found = find_window(d, kids[i], title);
    if (kids) XFree(kids);
  }
  return found;
}

static void xdnd_send(Display *d, Window to, Atom type, long l0, long l1, long l2, long l3, long l4) {
  XEvent ev = {0};
  ev.xclient.type = ClientMessage;
  ev.xclient.window = to;
  ev.xclient.message_type = type;
  ev.xclient.format = 32;
  ev.xclient.data.l[0] = l0;
  ev.xclient.data.l[1] = l1;
  ev.xclient.data.l[2] = l2;
  ev.xclient.data.l[3] = l3;
  ev.xclient.data.l[4] = l4;
  XSendEvent(d, to, False, NoEventMask, &ev);
  XFlush(d);
}

// An XDND source for one file: enter, position at the window's middle, then
// drop once accepted, and hand over the URI when asked. 0 when finished.
static int drop_file(Display *d, const char *title, const char *path) {
  Window target = find_window(d, DefaultRootWindow(d), title);
  if (!target) {
    fprintf(stderr, "xdrive: no window titled *%s*\n", title);
    return 1;
  }
  Window src = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 1, 1, 0, 0, 0);
  Atom enter = XInternAtom(d, "XdndEnter", False), position = XInternAtom(d, "XdndPosition", False);
  Atom status = XInternAtom(d, "XdndStatus", False), drop = XInternAtom(d, "XdndDrop", False);
  Atom finished = XInternAtom(d, "XdndFinished", False), selection = XInternAtom(d, "XdndSelection", False);
  Atom uri_list = XInternAtom(d, "text/uri-list", False), copy = XInternAtom(d, "XdndActionCopy", False);
  XSetSelectionOwner(d, selection, src, CurrentTime);
  // Percent-encoded, as file managers send it.
  char uri[4200];
  int n = snprintf(uri, sizeof(uri), "file://");
  for (const unsigned char *c = (const unsigned char *)path; *c && n < (int)sizeof(uri) - 8; c++) {
    if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || strchr("/-_.~", *c)) {
      uri[n++] = (char)*c;
    } else {
      n += snprintf(uri + n, sizeof(uri) - (size_t)n, "%%%02X", *c);
    }
  }
  snprintf(uri + n, sizeof(uri) - (size_t)n, "\r\n");
  XWindowAttributes a;
  XGetWindowAttributes(d, target, &a);
  int rx = 0, ry = 0;
  Window child;
  XTranslateCoordinates(d, target, DefaultRootWindow(d), a.width / 2, a.height / 2, &rx, &ry, &child);
  int like_hyprland = getenv("XDRIVE_DROP_LIKE_HYPRLAND") != NULL;
  int refuse = like_hyprland ? 3 : 0;
  if (like_hyprland) {
    Atom types[5] = { XInternAtom(d, "application/vnd.portal.filetransfer", False),
                      XInternAtom(d, "x-special/gnome-copied-files", False), XInternAtom(d, "UTF8_STRING", False),
                      XInternAtom(d, "text/plain;charset=utf-8", False), uri_list };
    XChangeProperty(d, src, XInternAtom(d, "XdndTypeList", False), XA_ATOM, 32, PropModeReplace,
                    (unsigned char *)types, 5);
    xdnd_send(d, target, enter, (long)src, 5L << 24 | 1, 0, 0, 0);
  } else {
    xdnd_send(d, target, enter, (long)src, 5L << 24, (long)uri_list, 0, 0);
  }
  xdnd_send(d, target, position, (long)src, 0, (long)rx << 16 | ry, CurrentTime, (long)copy);
  for (int tries = 0; tries < 300; tries++) { // up to 3 s
    while (XPending(d)) {
      XEvent ev;
      XNextEvent(d, &ev);
      if (ev.type == ClientMessage && ev.xclient.message_type == status) {
        if (!(ev.xclient.data.l[1] & 1)) {
          fprintf(stderr, "xdrive: the window refused the drop\n");
          return 1;
        }
        xdnd_send(d, target, drop, (long)src, 0, CurrentTime, 0, 0);
      } else if (ev.type == SelectionRequest) {
        XSelectionRequestEvent *r = &ev.xselectionrequest;
        int refused = refuse > 0;
        if (refused) {
          refuse--;
          fprintf(stderr, "xdrive: refusing the data request (like Hyprland without focus)\n");
        } else {
          XChangeProperty(d, r->requestor, r->property, uri_list, 8, PropModeReplace, (unsigned char *)uri,
                          (int)strlen(uri));
        }
        XEvent reply = {0};
        reply.xselection.type = SelectionNotify;
        reply.xselection.requestor = r->requestor;
        reply.xselection.selection = r->selection;
        reply.xselection.target = r->target;
        reply.xselection.property = refused ? None : r->property;
        reply.xselection.time = r->time;
        XSendEvent(d, r->requestor, False, NoEventMask, &reply);
        XFlush(d);
      } else if (ev.type == ClientMessage && ev.xclient.message_type == finished) {
        XDestroyWindow(d, src);
        return ev.xclient.data.l[1] & 1 ? 0 : 1;
      }
    }
    nap(10);
  }
  fprintf(stderr, "xdrive: the drop timed out\n");
  return 1;
}

static void nap(long ms) {
  struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
  nanosleep(&t, NULL);
}

int main(int argc, char **argv) {
  Display *d = XOpenDisplay(NULL);
  if (!d) {
    fprintf(stderr, "xdrive: no X display\n");
    return 1;
  }
  for (int i = 1; i < argc; i++) {
    const char *c = argv[i];
    if (i + 1 >= argc) {
      fprintf(stderr, "xdrive: %s needs an argument\n", c);
      return 1;
    }
    if (!strcmp(c, "drop")) {
      if (i + 2 >= argc) {
        fprintf(stderr, "xdrive: drop needs a window title and a path\n");
        return 1;
      }
      if (drop_file(d, argv[i + 1], argv[i + 2])) return 1;
      i += 2;
      continue;
    }
    if (!strcmp(c, "sleep")) {
      nap(atol(argv[++i]));
      continue;
    }
    if (!strcmp(c, "tap")) {
      if (i + 2 >= argc) {
        fprintf(stderr, "xdrive: tap needs a key and a count\n");
        return 1;
      }
      KeyCode kc = XKeysymToKeycode(d, XStringToKeysym(argv[++i]));
      int n = atoi(argv[++i]);
      if (!kc) {
        fprintf(stderr, "xdrive: no key %s\n", argv[i - 1]);
        return 1;
      }
      for (int k = 0; k < n; k++) {
        XTestFakeKeyEvent(d, kc, True, 0);
        XTestFakeKeyEvent(d, kc, False, 0);
      }
    } else if (!strcmp(c, "key") || !strcmp(c, "down") || !strcmp(c, "up")) {
      KeyCode kc = XKeysymToKeycode(d, XStringToKeysym(argv[++i]));
      if (!kc) {
        fprintf(stderr, "xdrive: no key %s\n", argv[i]);
        return 1;
      }
      if (strcmp(c, "up")) XTestFakeKeyEvent(d, kc, True, 0);
      if (!strcmp(c, "key")) {
        XFlush(d);
        nap(30);
      }
      if (strcmp(c, "down")) XTestFakeKeyEvent(d, kc, False, 0);
    } else if (!strcmp(c, "move") || !strcmp(c, "rel")) {
      if (i + 2 >= argc) {
        fprintf(stderr, "xdrive: %s needs X and Y\n", c);
        return 1;
      }
      int x = atoi(argv[++i]), y = atoi(argv[++i]);
      if (!strcmp(c, "move")) XTestFakeMotionEvent(d, -1, x, y, 0);
      else XTestFakeRelativeMotionEvent(d, x, y, 0);
    } else if (!strcmp(c, "click") || !strcmp(c, "press") || !strcmp(c, "release")) {
      unsigned b = (unsigned)atoi(argv[++i]);
      if (strcmp(c, "release")) XTestFakeButtonEvent(d, b, True, 0);
      if (!strcmp(c, "click")) {
        XFlush(d);
        nap(30);
      }
      if (strcmp(c, "press")) XTestFakeButtonEvent(d, b, False, 0);
    } else {
      fprintf(stderr, "xdrive: unknown command %s\n", c);
      return 1;
    }
    XFlush(d);
    nap(40);
  }
  XCloseDisplay(d);
  return 0;
}
