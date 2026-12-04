#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "stack/stack.h"

static void print_help(void) {
  printf("Usage: kernel_stack <command> [value]\n\n"
         "  set-size <size>  Set maximum number of elements (> 0)\n"
         "  push <integer>   Push a signed 32-bit integer\n"
         "  pop              Pop one integer or print NULL\n"
         "  unwind           Pop integers until the stack is empty\n"
         "  --help           Show this help\n");
}

static int parse_integer(const char *text, int32_t *value) {
  const char *digit = text;
  char *end;
  long long parsed;

  if (*digit == '-' || *digit == '+') digit++;
  if (*digit == '\0') return -EINVAL;
  for (; *digit != '\0'; digit++) {
    if (*digit < '0' || *digit > '9') return -EINVAL;
  }

  errno = 0;
  parsed = strtoll(text, &end, 10);
  if (errno == ERANGE || parsed < INT32_MIN || parsed > INT32_MAX)
    return -ERANGE;
  if (*end != '\0') return -EINVAL;

  *value = (int32_t)parsed;
  return 0;
}

static int print_error(int error, const char *command) {
  if (error == ERANGE && strcmp(command, "push") == 0)
    fprintf(stderr, "ERROR: stack is full\n");
  else if (error == EINVAL && strcmp(command, "set-size") == 0)
    fprintf(stderr, "ERROR: size is smaller than the current stack size\n");
  else
    fprintf(stderr, "ERROR: %s\n", strerror(error));

  return -error;
}

static int read_value(int fd, int32_t *value) {
  ssize_t count;

  do {
    count = read(fd, value, sizeof(*value));
  } while (count < 0 && errno == EINTR);

  if (count < 0) return -errno;
  if (count == 0) return 0;
  if (count != sizeof(*value)) return -EIO;
  return 1;
}

int main(int argc, char *argv[]) {
  const char *command;
  int32_t value = 0;
  bool set, push_command, pop_command, unwind;
  int fd, result = 0;

  if (argc == 2 && (strcmp(argv[1], "--help") == 0 ||
                    strcmp(argv[1], "-h") == 0)) {
    print_help();
    return 0;
  }
  if (argc < 2) {
    print_help();
    return -EINVAL;
  }

  command = argv[1];
  set = strcmp(command, "set-size") == 0;
  push_command = strcmp(command, "push") == 0;
  pop_command = strcmp(command, "pop") == 0;
  unwind = strcmp(command, "unwind") == 0;

  if ((!set && !push_command && !pop_command && !unwind) ||
      argc != ((set || push_command) ? 3 : 2)) {
    fprintf(stderr, "ERROR: invalid arguments; use --help\n");
    return -EINVAL;
  }

  if (set || push_command) {
    result = parse_integer(argv[2], &value);
    if (result != 0) {
      fprintf(stderr, "ERROR: expected a signed 32-bit integer\n");
      return result;
    }
    if (set && value <= 0) {
      fprintf(stderr, "ERROR: size should be > 0\n");
      return -EINVAL;
    }
  }

  fd = open(INT_STACK_DEVICE, O_RDWR | O_CLOEXEC);
  if (fd < 0) return print_error(errno, "open");

  if (set) {
    do {
      result = ioctl(fd, INT_STACK_SET_SIZE, &value);
    } while (result < 0 && errno == EINTR);
    if (result < 0) result = -errno;
  } else if (push_command) {
    ssize_t count;
    do {
      count = write(fd, &value, sizeof(value));
    } while (count < 0 && errno == EINTR);
    result = count < 0 ? -errno : (count == sizeof(value) ? 0 : -EIO);
  } else {
    do {
      result = read_value(fd, &value);
      if (result < 0) break;
      if (result == 0) {
        if (pop_command) puts("NULL");
        break;
      }
      printf("%" PRId32 "\n", value);
    } while (unwind);
    if (result > 0) result = 0;
  }

  if (close(fd) < 0 && result == 0) result = -errno;
  if (result < 0) return print_error(-result, command);
  if (fflush(stdout) == EOF) return print_error(errno, "output");
  return 0;
}
