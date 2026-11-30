// padsim: a virtual gamepad through uinput, for testing the Linux evdev path
// without a person. It looks like a wired Xbox 360 pad (xpad's codes and
// ranges), plays the commands it's given, answers force-feedback uploads and
// prints every rumble it gets, then unplugs (a disconnect for the game).
//
//   out/tools/padsim wait 1500 press a down lb axis lx -32768 axis rt 255 hat 0 -1 wait 200 up lb wait 500
//
//   wait MS                     sleep (rumble requests are still answered)
//   press B | down B | up B     a b x y lb rb lt rt back start guide ls rs (press: down, 30 ms, up)
//   axis A V                    lx ly rx ry (-32768..32767), lt rt (0..255)
//   hat X Y                     d-pad, each -1, 0 or 1
//   burst B N                   N presses in one write: one frame for the game
//
// Needs write access to /dev/uinput.
#include <fcntl.h>
#include <linux/uinput.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static int fd;
static struct ff_effect effects[16];

static long now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void emit(int type, int code, int value) {
  struct input_event ev = { .type = (unsigned short)type, .code = (unsigned short)code, .value = value };
  if (write(fd, &ev, sizeof(ev)) != sizeof(ev)) perror("padsim: write");
}

static void sync_report(void) {
  emit(EV_SYN, SYN_REPORT, 0);
}

// Answers the kernel's force-feedback requests (a client's EVIOCSFF blocks
// until we do) and prints what plays.
static void service(int ms) {
  long end = now_ms() + ms;
  for (;;) {
    long left = end - now_ms();
    if (left < 0) left = 0;
    struct pollfd p = { .fd = fd, .events = POLLIN };
    if (poll(&p, 1, (int)left) <= 0) {
      if (now_ms() >= end) return;
      continue;
    }
    struct input_event ev;
    if (read(fd, &ev, sizeof(ev)) != sizeof(ev)) continue;
    if (ev.type == EV_UINPUT && ev.code == UI_FF_UPLOAD) {
      struct uinput_ff_upload up = { .request_id = (unsigned)ev.value };
      ioctl(fd, UI_BEGIN_FF_UPLOAD, &up);
      if (up.effect.id >= 0 && up.effect.id < 16) effects[up.effect.id] = up.effect;
      up.retval = 0;
      ioctl(fd, UI_END_FF_UPLOAD, &up);
    } else if (ev.type == EV_UINPUT && ev.code == UI_FF_ERASE) {
      struct uinput_ff_erase er = { .request_id = (unsigned)ev.value };
      ioctl(fd, UI_BEGIN_FF_ERASE, &er);
      er.retval = 0;
      ioctl(fd, UI_END_FF_ERASE, &er);
    } else if (ev.type == EV_FF && ev.code < 16) {
      struct ff_effect *fx = &effects[ev.code];
      printf("padsim: rumble %s strong %u weak %u\n", ev.value ? "play" : "stop", fx->u.rumble.strong_magnitude,
             fx->u.rumble.weak_magnitude);
      fflush(stdout);
    }
  }
}

static int button(const char *name) {
  static const struct { const char *name; int code; } map[] = {
    { "a", BTN_SOUTH }, { "b", BTN_EAST }, { "x", BTN_NORTH }, { "y", BTN_WEST }, // xpad: X reports as BTN_NORTH
    { "lb", BTN_TL }, { "rb", BTN_TR }, { "back", BTN_SELECT }, { "start", BTN_START }, { "guide", BTN_MODE },
    { "ls", BTN_THUMBL }, { "rs", BTN_THUMBR },
  };
  for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
    if (!strcmp(map[i].name, name)) return map[i].code;
  }
  return -1;
}

static void set_button(const char *name, int down) {
  if (!strcmp(name, "lt") || !strcmp(name, "rt")) {
    emit(EV_ABS, !strcmp(name, "lt") ? ABS_Z : ABS_RZ, down ? 255 : 0);
    return;
  }
  int code = button(name);
  if (code < 0) {
    fprintf(stderr, "padsim: no button %s\n", name);
    exit(1);
  }
  emit(EV_KEY, code, down);
}

int main(int argc, char **argv) {
  fd = open("/dev/uinput", O_RDWR | O_NONBLOCK);
  if (fd < 0) {
    perror("padsim: /dev/uinput");
    return 1;
  }
  ioctl(fd, UI_SET_EVBIT, EV_KEY);
  ioctl(fd, UI_SET_EVBIT, EV_ABS);
  ioctl(fd, UI_SET_EVBIT, EV_FF);
  int keys[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR };
  for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) ioctl(fd, UI_SET_KEYBIT, keys[i]);
  ioctl(fd, UI_SET_FFBIT, FF_RUMBLE);

  struct uinput_setup setup = { .id = { .bustype = BUS_USB, .vendor = 0x045E, .product = 0x028E, .version = 1 },
                                .ff_effects_max = 16 };
  snprintf(setup.name, sizeof(setup.name), "padsim Xbox 360 Controller");
  int sticks[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY };
  for (unsigned i = 0; i < 4; i++) {
    struct uinput_abs_setup a = { .code = (unsigned short)sticks[i], .absinfo = { .minimum = -32768, .maximum = 32767, .flat = 128 } };
    ioctl(fd, UI_SET_ABSBIT, sticks[i]);
    ioctl(fd, UI_ABS_SETUP, &a);
  }
  int triggers[] = { ABS_Z, ABS_RZ };
  for (unsigned i = 0; i < 2; i++) {
    struct uinput_abs_setup a = { .code = (unsigned short)triggers[i], .absinfo = { .minimum = 0, .maximum = 255 } };
    ioctl(fd, UI_SET_ABSBIT, triggers[i]);
    ioctl(fd, UI_ABS_SETUP, &a);
  }
  int hats[] = { ABS_HAT0X, ABS_HAT0Y };
  for (unsigned i = 0; i < 2; i++) {
    struct uinput_abs_setup a = { .code = (unsigned short)hats[i], .absinfo = { .minimum = -1, .maximum = 1 } };
    ioctl(fd, UI_SET_ABSBIT, hats[i]);
    ioctl(fd, UI_ABS_SETUP, &a);
  }
  if (ioctl(fd, UI_DEV_SETUP, &setup) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
    perror("padsim: create");
    return 1;
  }
  printf("padsim: connected\n");
  fflush(stdout);

  for (int i = 1; i < argc; i++) {
    const char *c = argv[i];
    if (!strcmp(c, "wait") && i + 1 < argc) {
      service(atoi(argv[++i]));
    } else if ((!strcmp(c, "press") || !strcmp(c, "down") || !strcmp(c, "up")) && i + 1 < argc) {
      const char *b = argv[++i];
      if (strcmp(c, "up")) {
        set_button(b, 1);
        sync_report();
      }
      if (!strcmp(c, "press")) service(30);
      if (strcmp(c, "down")) {
        set_button(b, 0);
        sync_report();
      }
    } else if (!strcmp(c, "burst") && i + 2 < argc) {
      const char *b = argv[++i];
      int n = atoi(argv[++i]);
      for (int k = 0; k < n; k++) {
        set_button(b, 1);
        sync_report();
        set_button(b, 0);
        sync_report();
      }
    } else if (!strcmp(c, "axis") && i + 2 < argc) {
      const char *a = argv[++i];
      int v = atoi(argv[++i]);
      int code = !strcmp(a, "lx") ? ABS_X : !strcmp(a, "ly") ? ABS_Y : !strcmp(a, "rx") ? ABS_RX
               : !strcmp(a, "ry") ? ABS_RY : !strcmp(a, "lt") ? ABS_Z : !strcmp(a, "rt") ? ABS_RZ : -1;
      if (code < 0) {
        fprintf(stderr, "padsim: no axis %s\n", a);
        return 1;
      }
      emit(EV_ABS, code, v);
      sync_report();
    } else if (!strcmp(c, "hat") && i + 2 < argc) {
      emit(EV_ABS, ABS_HAT0X, atoi(argv[++i]));
      emit(EV_ABS, ABS_HAT0Y, atoi(argv[++i]));
      sync_report();
    } else {
      fprintf(stderr, "padsim: unknown command %s\n", c);
      return 1;
    }
    service(10);
  }
  ioctl(fd, UI_DEV_DESTROY);
  close(fd);
  printf("padsim: disconnected\n");
  return 0;
}
