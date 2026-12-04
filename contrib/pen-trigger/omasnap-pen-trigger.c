/*
 * omasnap-pen-trigger: the pen's side button starts a screenshot.
 *
 * Watches every evdev device that is a pen with a side button (the Surface
 * Slim Pen on hid-multitouch, iptsd's virtual pen, Wacom/Elan digitizers)
 * and runs a command when the side button is pressed while the pen hovers
 * without touching. Omasnap then sees the pen drag the region and opens its
 * editor in pen mode by itself; no flag is needed.
 *
 * Reads the devices without grabbing them, so the pen keeps working
 * normally. Needs read access to /dev/input/event* (the `input` group).
 * Blocks in poll(): no wakeups while the pen is away.
 *
 *   omasnap-pen-trigger [--button stylus|stylus2] [--verbose] [-- command…]
 *
 * The default command is `omarchy-capture-screenshot`. Nothing runs while an
 * Omasnap overlay is already up, so the button cannot close or stack one.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

#define MAX_DEVICES 16
#define DEBOUNCE_MS 1500
#define BITS_PER_LONG (sizeof(long) * 8)
#define NLONGS(x) (((x) + BITS_PER_LONG - 1) / BITS_PER_LONG)

struct pen {
  int fd;
  char path[300];
  char name[128];
  bool near;     /* BTN_TOOL_PEN or BTN_TOOL_RUBBER down */
  bool touching; /* BTN_TOUCH down */
};

static struct pen pens[MAX_DEVICES];
static int pen_count;
static int button = BTN_STYLUS;
static bool verbose;
static char *default_command[] = {"omarchy-capture-screenshot", NULL};
static char **command = default_command;

static bool has_bit(const unsigned long *bits, int bit) {
  return bits[bit / BITS_PER_LONG] & (1UL << (bit % BITS_PER_LONG));
}

static long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool is_open(const char *path) {
  for (int i = 0; i < pen_count; ++i)
    if (strcmp(pens[i].path, path) == 0)
      return true;
  return false;
}

static void try_open(const char *path) {
  if (pen_count >= MAX_DEVICES || is_open(path))
    return;
  int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0)
    return;
  /* A digitizer: a pen tool with the button, on absolute axes with
   * pressure. Virtual keyboards (kmonad, uinput) claim every key code, so
   * the keys alone are not enough. */
  unsigned long keys[NLONGS(KEY_MAX + 1)] = {0};
  unsigned long axes[NLONGS(ABS_MAX + 1)] = {0};
  if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 ||
      ioctl(fd, EVIOCGBIT(EV_ABS, sizeof axes), axes) < 0 ||
      !has_bit(keys, BTN_TOOL_PEN) || !has_bit(keys, button) ||
      !has_bit(axes, ABS_X) || !has_bit(axes, ABS_Y) ||
      !has_bit(axes, ABS_PRESSURE)) {
    close(fd);
    return;
  }
  struct pen *pen = &pens[pen_count++];
  memset(pen, 0, sizeof *pen);
  pen->fd = fd;
  snprintf(pen->path, sizeof pen->path, "%s", path);
  if (ioctl(fd, EVIOCGNAME(sizeof pen->name), pen->name) < 0)
    snprintf(pen->name, sizeof pen->name, "unknown");
  /* A pen already hovering when we start: read its current state. */
  unsigned long state[NLONGS(KEY_MAX + 1)] = {0};
  if (ioctl(fd, EVIOCGKEY(sizeof state), state) >= 0) {
    pen->near = has_bit(state, BTN_TOOL_PEN) || has_bit(state, BTN_TOOL_RUBBER);
    pen->touching = has_bit(state, BTN_TOUCH);
  }
  fprintf(stderr, "watching %s (%s)\n", pen->path, pen->name);
}

static void scan(void) {
  DIR *dir = opendir("/dev/input");
  if (!dir)
    return;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (strncmp(entry->d_name, "event", 5) != 0)
      continue;
    char path[300];
    snprintf(path, sizeof path, "/dev/input/%s", entry->d_name);
    try_open(path);
  }
  closedir(dir);
}

static void drop(int index) {
  fprintf(stderr, "lost %s (%s)\n", pens[index].path, pens[index].name);
  close(pens[index].fd);
  pens[index] = pens[--pen_count];
}

/* Whether an Omasnap overlay (layer namespace "omasnap") is mapped. */
static bool overlay_open(void) {
  FILE *layers = popen("hyprctl layers -j 2>/dev/null", "r");
  if (!layers)
    return false;
  bool open = false;
  char line[512];
  while (fgets(line, sizeof line, layers))
    if (strstr(line, "\"namespace\": \"omasnap\""))
      open = true;
  pclose(layers);
  return open;
}

static void trigger(void) {
  static long long last;
  const long long now = now_ms();
  if (now - last < DEBOUNCE_MS)
    return;
  last = now;
  if (overlay_open()) {
    if (verbose)
      fprintf(stderr, "side button: overlay already open, ignored\n");
    return;
  }
  /* Ignored signals survive exec. The child gets SIGCHLD back (or Qt's
   * QProcess in Omasnap cannot reap hyprctl and every capture fails), and
   * SIGPIPE too, which systemd ignores for services. */
  posix_spawnattr_t attributes;
  posix_spawnattr_init(&attributes);
  sigset_t defaults;
  sigemptyset(&defaults);
  sigaddset(&defaults, SIGCHLD);
  sigaddset(&defaults, SIGPIPE);
  posix_spawnattr_setsigdefault(&attributes, &defaults);
  sigset_t unblocked;
  sigemptyset(&unblocked);
  posix_spawnattr_setsigmask(&attributes, &unblocked);
  posix_spawnattr_setflags(&attributes,
                           POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);
  pid_t child;
  int error =
      posix_spawnp(&child, command[0], NULL, &attributes, command, environ);
  posix_spawnattr_destroy(&attributes);
  if (error)
    fprintf(stderr, "could not run %s: %s\n", command[0], strerror(error));
  else if (verbose)
    fprintf(stderr, "side button: ran %s\n", command[0]);
}

static void handle(struct pen *pen, const struct input_event *event) {
  if (event->type != EV_KEY)
    return;
  switch (event->code) {
  case BTN_TOOL_PEN:
  case BTN_TOOL_RUBBER:
    pen->near = event->value != 0;
    return;
  case BTN_TOUCH:
    pen->touching = event->value != 0;
    return;
  default:
    break;
  }
  if (event->code != button || event->value != 1)
    return;
  if (verbose)
    fprintf(stderr, "side button on %s: near=%d touching=%d\n", pen->name,
            pen->near, pen->touching);
  if (pen->near && !pen->touching)
    trigger();
}

static void usage(void) {
  fprintf(stderr, "usage: omasnap-pen-trigger [--button stylus|stylus2] "
                  "[--verbose] [-- command...]\n");
  exit(2);
}

int main(int argc, char **argv) {
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--") == 0) {
      if (i + 1 >= argc)
        usage();
      command = &argv[i + 1];
      break;
    } else if (strcmp(argv[i], "--verbose") == 0) {
      verbose = true;
    } else if (strcmp(argv[i], "--button") == 0 && i + 1 < argc) {
      ++i;
      if (strcmp(argv[i], "stylus") == 0)
        button = BTN_STYLUS;
      else if (strcmp(argv[i], "stylus2") == 0)
        button = BTN_STYLUS2;
      else
        usage();
    } else {
      usage();
    }
  }
  /* Children are fire-and-forget: let the kernel reap them. */
  signal(SIGCHLD, SIG_IGN);
  setvbuf(stderr, NULL, _IOLBF, 0);

  int watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
  if (watch >= 0)
    inotify_add_watch(watch, "/dev/input", IN_CREATE | IN_ATTRIB);
  scan();
  if (pen_count == 0)
    fprintf(stderr, "no pen yet; waiting for one to appear\n");

  for (;;) {
    struct pollfd fds[MAX_DEVICES + 1];
    int count = 0;
    if (watch >= 0)
      fds[count++] = (struct pollfd){.fd = watch, .events = POLLIN};
    const int first_pen = count;
    for (int i = 0; i < pen_count; ++i)
      fds[count++] = (struct pollfd){.fd = pens[i].fd, .events = POLLIN};
    if (poll(fds, count, -1) < 0) {
      if (errno == EINTR)
        continue;
      perror("poll");
      return 1;
    }
    if (watch >= 0 && fds[0].revents) {
      char buffer[4096];
      while (read(watch, buffer, sizeof buffer) > 0) {
      }
      scan();
    }
    /* Walk backwards: drop() moves the last pen into the freed slot. */
    for (int i = count - 1; i >= first_pen; --i) {
      const int index = i - first_pen;
      if (index >= pen_count || !fds[i].revents)
        continue;
      if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
        drop(index);
        continue;
      }
      struct input_event events[64];
      ssize_t got;
      while ((got = read(pens[index].fd, events, sizeof events)) > 0)
        for (size_t e = 0; e < (size_t)got / sizeof *events; ++e)
          handle(&pens[index], &events[e]);
      if (got < 0 && errno != EAGAIN && errno != EINTR)
        drop(index);
    }
  }
}
