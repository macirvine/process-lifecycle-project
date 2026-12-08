#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_CHILDREN 20
#define ZOMBIE_TIMEOUT_MS 2000
#define POLL_INTERVAL_MS 5
#define WORKER_PATH "./proclab-worker"
#define WORKER_NAME "proclab-worker"

typedef struct {
  pid_t pid;
  int expected_exit;
} Child;

// Provided argument-handling code. Read and understand it before continuing.
static void print_usage(FILE *out, const char *program) {
  fprintf(out, "Usage: %s <N>\n", program);
}

static int parse_child_count(const char *text, int *count_out) {
  errno = 0;
  char *end = NULL;
  long value = strtol(text, &end, 10);

  if (errno != 0 || end == text || *end != '\0' || value < 0 ||
      value > MAX_CHILDREN) {
    return 0;
  }

  *count_out = (int)value;
  return 1;
}

static int read_proc_status(pid_t pid, char *name, size_t name_size, char *state_out) {
  char path[64];
  int path_len = snprintf(path, sizeof(path), "/proc/%ld/status", (long)pid);
  if (path_len < 0 || (size_t)path_len >= sizeof(path)) {
    return 0;
  }

  FILE *stream = fopen(path, "r");
  if (stream == NULL) {
    return 0;
  }
  char line[4096]; //made arbitrarily long just make sure
  int success = 0;
  if (fgets(line, sizeof(line), stream) != NULL) {
    char *open_paren = strchr(line, '(');
    char *close_paren = strrchr(line, ')');
    if (open_paren != NULL && close_paren != NULL
      && close_paren > open_paren && close_paren[1] == ' ' && close_paren[2] != '\0' &&
      close_paren[2] != '\n') {
      size_t process_name_len = (size_t)(close_paren - open_paren - 1);
      if (process_name_len < name_size) {
        memcpy(name, open_paren + 1, process_name_len);
        name[process_name_len] = '\0';
        *state_out = close_paren[2];
        success = 1;
      }
    }
  }
  if (fclose(stream) != 0) {
    return 0;
  }
  return success;
}

static int timespec_expired(const struct timespec *start, const struct timespec *end) {
  return start->tv_sec > end->tv_sec || (start->tv_sec == end->tv_sec &&
    start->tv_nsec >= end->tv_nsec);
}

static void add_milli(struct timespec *time_val, long millis) {
  time_val->tv_sec += millis / 1000;
  time_val->tv_nsec += (millis % 1000) * 1000000L;
  if (time_val->tv_nsec >= 1000000000L) {
    time_val->tv_sec += 1;
    time_val->tv_nsec -= 1000000000L;
  }
}

static int sleep_for_poll_int(void) {
  struct timespec interval = {
    .tv_sec = 0,
    .tv_nsec = POLL_INTERVAL_MS * 1000000L,
  };

  while (nanosleep(&interval, &interval) == -1) {
    if (errno != EINTR) {
      return 0;
    }
  }
  return 1;
}


static int observe_zombie(const Child *child) {
  struct timespec deadline;
  if (clock_gettime(CLOCK_MONOTONIC, &deadline) == -1) {
    return 0;
  }
  add_milli(&deadline, ZOMBIE_TIMEOUT_MS);

  for (;;) {
    char name[256];
    char state = '\0';
    if (read_proc_status(child->pid, name, sizeof(name), &state) &&
      strcmp(name, WORKER_NAME) == 0 && state == 'Z') {
      return 1;
    }
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == -1 || timespec_expired(&now, &deadline)) {
      return 0;
    }
    if (!sleep_for_poll_int()) {
      return 0;
    }
  }
}

static int reap_children(const Child *children, int first_index, int child_count) {
  int success = 1;
  for (int i = first_index; i < child_count; i++) {
    int status = 0;
    pid_t result;
    do {
      result = waitpid(children[i].pid, &status, 0);
    } while (result == -1 && errno == EINTR);

    if (result == -1) {
      fprintf(stderr, "waitpid(%ld): %s\n", (long)children[i].pid, strerror(errno));
      success = 0;
      continue;
    }
    if (!WIFEXITED(status)) {
      fprintf(stderr, "child index %d did not exit normally\n", i);
      success = 0;
    }
  }
  return success;
}

int main(int argc, char **argv) {
  // Keep parent output in deterministic order, even when redirected to a file.
  setvbuf(stdout, NULL, _IONBF, 0);

  int child_count;
  if (argc != 2 || !parse_child_count(argv[1], &child_count)) {
    print_usage(stderr, argv[0]);
    return 1;
  }

  if (child_count == 0) {
    printf("DONE spawned=0 reaped=0\n");
    return 0;
  }

  Child *children = calloc((size_t)child_count, sizeof(*children));
  if (children == NULL) {
    fprintf(stderr, "calloc: %s\n", strerror(errno));
    return 1;
  }

  int total_spawned = 0;
  int total_reaped = 0;
  //int exit_code = 1;

  for (int i = 0; i < child_count; i++) {
    int expected_exit = 10 + i;
    pid_t pid = fork();
    if (pid == -1) {
      fprintf(stderr, "fork: %s\n", strerror(errno));
      goto failure;
    }

    if (pid == 0) {
      char exit_text[16];
      int written = snprintf(exit_text, sizeof(exit_text), "%d", expected_exit);
      if (written < 0 || (size_t)written >= sizeof(exit_text)) {
        dprintf(STDERR_FILENO, "could not format worker exit code\n");
        _exit(127);
      }
      execl(WORKER_PATH, WORKER_NAME, exit_text, (char *)NULL);
      dprintf(STDERR_FILENO, "exec %s: %s\n", WORKER_PATH, strerror(errno));
      _exit(127);
    }

    children[i].pid = pid;
    children[i].expected_exit = expected_exit;
    total_spawned++;
    printf("SPAWN index=%d pid=%ld exit=%d\n", i, (long)pid, expected_exit);
  }

  for (int i = 0; i < child_count; i++) {
    if (observe_zombie(&children[i])) {
      fprintf(stderr, "timed out observing index %d (pid %ld) as a worker zombie\n",
        i, (long)children[i].pid);
      goto failure;
    }
    printf("ZOMBIE index=%d pid=%ld name=%s state=Z\n", i, (long)children[i].pid, WORKER_NAME);
  }

  for (int i = 0; i < child_count; i++) {
    int status = 0;
    pid_t result;
    do {
      result = waitpid(children[i].pid, &status, 0);
    } while (result == -1 && errno == EINTR);
    if (result == -1) {
      fprintf(stderr, "waitpid(%ld): %s\n", (long)children[i].pid, strerror(errno));
      goto failure;
    }
    total_reaped++;
    if (!WIFEXITED(status)) {
      fprintf(stderr, "child index %d did not exit normally\n", i);
      goto failure;
    }

    int actual_exit = WEXITSTATUS(status);
    if (actual_exit != children[i].expected_exit) {
      fprintf(stderr, "child index %d exited with %d, expected %d\n", i, actual_exit, children[i].expected_exit);
    }
    printf("REAP index=%d pid=%ld exit=%d\n", i, (long)children[i].pid, actual_exit);
  }
  printf("DONE spawned=%d reaped=%d\n", total_spawned, total_reaped);
  free(children);
  return 0;

  failure:
if (!reap_children(children, total_reaped, total_spawned)) {
  fprintf(stderr, "one or more children could not be reaped\n");
}
}
