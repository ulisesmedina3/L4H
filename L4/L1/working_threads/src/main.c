#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int shared_array[20] = {0};

#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NUM_THREADS 3
#define ARRAY_SIZE 20
#define FIRST_CPU 4
#define LAST_CPU 6
#define RUN_SECONDS 40
#define WAIT_US 300000

int shared_array[ARRAY_SIZE] = {0};
static pthread_mutex_t array_mutex = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
  int id;
  int nice_value;
  int failed;
} ThreadData;


// Internal helper struct used only within the function to read raw ticks
typedef struct {
  unsigned long long user;
  unsigned long long nice;
  unsigned long long system;
  unsigned long long idle;
} cpu_ticks_t;

// Helper function to read raw ticks once from /proc/stat
cpu_ticks_t read_cpu_ticks(int cpu_num) {
  cpu_ticks_t ticks = {0, 0, 0, 0};
  FILE* fp = fopen("/proc/stat", "r");
  if (!fp) return ticks;

  char line[256];
  char target_cpu_str[16];
  snprintf(target_cpu_str, sizeof(target_cpu_str), "cpu%d", cpu_num);

  while (fgets(line, sizeof(line), fp)) {
    if (strncmp(line, target_cpu_str, strlen(target_cpu_str)) == 0 &&
        line[strlen(target_cpu_str)] == ' ') {
      sscanf(line, "%*s %llu %llu %llu %llu", &ticks.user, &ticks.nice,
             &ticks.system, &ticks.idle);
      break;
    }
  }
  fclose(fp);
  return ticks;
}

// Required function: computes and returns the current CPU usage percentage via
// delta sampling
double get_cpu_usage_percentage(int cpu_num) {
  // Take sample 1
  cpu_ticks_t t1 = read_cpu_ticks(cpu_num);

  // Wait for a short sampling window (e.g., 200 milliseconds)
  usleep(200000);

  // Take sample 2
  cpu_ticks_t t2 = read_cpu_ticks(cpu_num);

  unsigned long long total1 = t1.user + t1.nice + t1.system + t1.idle;
  unsigned long long active1 = t1.user + t1.nice + t1.system;

  unsigned long long total2 = t2.user + t2.nice + t2.system + t2.idle;
  unsigned long long active2 = t2.user + t2.nice + t2.system;

  unsigned long long total_delta = total2 - total1;
  unsigned long long active_delta = active2 - active1;

  if (total_delta == 0) return 0.0;

  // Return real-time percentage
  return ((double)active_delta / (double)total_delta) * 100.0;
}


// Monotonic time is unaffected by changes to the system clock.
static double MonotonicSeconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return now.tv_sec + now.tv_nsec / 1000000000.0;
}

// Convert the scheduling policy returned by pthread_getschedparam to text.
static const char *PolicyName(int policy) {
  switch (policy) {
    case SCHED_OTHER:
      return "SCHED_OTHER";
    case SCHED_FIFO:
      return "SCHED_FIFO";
    case SCHED_RR:
      return "SCHED_RR";
    case SCHED_BATCH:
      return "SCHED_BATCH";
    case SCHED_IDLE:
      return "SCHED_IDLE";
    default:
      return "UNKNOWN";
  }
}

// Compare the measured usage of CPUs 4, 5 and 6.
static int FindLeastUsedCPU(double usage[3]) {
  int best_cpu = FIRST_CPU;
  double lowest_usage = 101.0;
  for (int cpu = FIRST_CPU; cpu <= LAST_CPU; ++cpu) {
    double current_usage = get_cpu_usage_percentage(cpu);
    usage[cpu - FIRST_CPU] = current_usage;
    if (current_usage < lowest_usage) {
      lowest_usage = current_usage;
      best_cpu = cpu;
    }
  }
  return best_cpu;
}

// All three threads execute this function with different IDs and nice values.
static void *WorkingThread(void *arg) {
  ThreadData *data = arg;
  const double deadline = MonotonicSeconds() + RUN_SECONDS;
  unsigned int seed = (unsigned int)time(NULL) + (unsigned int)data->id;

  // On Linux, PRIO_PROCESS with ID 0 sets the calling thread's nice value.
  if (setpriority(PRIO_PROCESS, 0, data->nice_value) == -1) {
    perror("setpriority");
    data->failed = 1;
    return NULL;
  }

  while (MonotonicSeconds() < deadline) {
    // The supplied CPU function samples for 200 ms per core (600 ms total).
    // Do not start another full measurement when the deadline is too close.
    double remaining = deadline - MonotonicSeconds();
    if (remaining <= 0.0) {
      break;
    }
    if (remaining < 0.65) {
      usleep((useconds_t)(remaining * 1000000.0));
      continue;
    }

    double usage[3];
    int selected_cpu = FindLeastUsedCPU(usage);
    if (MonotonicSeconds() >= deadline) {
      break;
    }

    // Bind only the calling thread to the currently least-loaded CPU.
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(selected_cpu, &cpuset);
    if (sched_setaffinity(0, sizeof(cpuset), &cpuset) == -1) {
      perror("sched_setaffinity");
      data->failed = 1;
      return NULL;
    }

    // Get the actual policy, priority and nice value, not just the targets.
    int policy;
    struct sched_param parameters;
    int rc = pthread_getschedparam(pthread_self(), &policy, &parameters);
    if (rc != 0) {
      fprintf(stderr, "pthread_getschedparam: %s\n", strerror(rc));
      data->failed = 1;
      return NULL;
    }
    errno = 0;
    int nice_value = getpriority(PRIO_PROCESS, 0);
    if (errno != 0) {
      perror("getpriority");
      data->failed = 1;
      return NULL;
    }

    // Each thread has its own random seed. The index is between 0 and 19.
    int index = (int)(rand_r(&seed) % ARRAY_SIZE);

    // Protect the shared array so the update and count form one atomic action.
    pthread_mutex_lock(&array_mutex);
    shared_array[index] = data->id;
    int count = 0;
    for (int i = 0; i < ARRAY_SIZE; ++i) {
      if (shared_array[i] == data->id) {
        ++count;
      }
    }

    // sched_getcpu verifies which CPU is actually executing this thread.
    printf("Thread %d | pthread_self: %lu | Count: %d/%d | "
           "CPU: %d | Policy: %s | Priority: %d | Nice: %d | "
           "Loads: CPU4=%.1f%% CPU5=%.1f%% CPU6=%.1f%%\n",
           data->id, (unsigned long)pthread_self(), count, ARRAY_SIZE,
           sched_getcpu(), PolicyName(policy), parameters.sched_priority,
           nice_value, usage[0], usage[1], usage[2]);
    fflush(stdout);
    pthread_mutex_unlock(&array_mutex);

    // Normally sleep for 300 ms; shorten only the final sleep at the deadline.
    remaining = deadline - MonotonicSeconds();
    if (remaining > 0.0) {
      useconds_t wait_us = WAIT_US;
      if (remaining < WAIT_US / 1000000.0) {
        wait_us = (useconds_t)(remaining * 1000000.0);
      }
      usleep(wait_us);
    }
  }
  return NULL;
}

int main(int argc, char *argv[]) {
  // Default path assumes execution from L1/working_threads/build.
  const char *load_path = argc > 1 ? argv[1] :
      "../../cpu_load_gen/build/cpu_load_gen";

  // Verify the required CPUs are available in this Linux environment.
  cpu_set_t available_cpus;
  if (sched_getaffinity(0, sizeof(available_cpus), &available_cpus) == -1) {
    perror("sched_getaffinity");
    return EXIT_FAILURE;
  }
  for (int cpu = FIRST_CPU; cpu <= LAST_CPU; ++cpu) {
    if (!CPU_ISSET(cpu, &available_cpus)) {
      fprintf(stderr, "Required CPU %d is not available to this process.\n", cpu);
      return EXIT_FAILURE;
    }
  }
  if (access(load_path, X_OK) == -1) {
    perror(load_path);
    return EXIT_FAILURE;
  }

  // Start the provided load generator before creating any worker threads.
  pid_t child_pid = fork();
  if (child_pid == -1) {
    perror("fork");
    return EXIT_FAILURE;
  }
  if (child_pid == 0) {
    execl(load_path, "cpu_load_gen", (char *)NULL);
    perror("execl");
    _exit(EXIT_FAILURE);
  }

  pthread_t threads[NUM_THREADS];
  ThreadData data[NUM_THREADS] = {{1, 5, 0}, {2, 10, 0}, {3, 15, 0}};
  int created = 0;
  int failed = 0;

  // Give each worker a separate argument structure that remains valid.
  for (int i = 0; i < NUM_THREADS; ++i) {
    int rc = pthread_create(&threads[i], NULL, WorkingThread, &data[i]);
    if (rc != 0) {
      fprintf(stderr, "pthread_create: %s\n", strerror(rc));
      failed = 1;
      break;
    }
    ++created;
  }

  // Wait for every successfully created worker to finish.
  for (int i = 0; i < created; ++i) {
    int rc = pthread_join(threads[i], NULL);
    if (rc != 0) {
      fprintf(stderr, "pthread_join: %s\n", strerror(rc));
      return EXIT_FAILURE;
    }
    if (data[i].failed) {
      failed = 1;
    }
  }

  // Reap the child process so it does not remain as a zombie.
  int status;
  pid_t waited;
  do {
    waited = waitpid(child_pid, &status, 0);
  } while (waited == -1 && errno == EINTR);
  if (waited == -1) {
    perror("waitpid");
    failed = 1;
  } else if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fprintf(stderr, "Load generator exited unsuccessfully.\n");
    failed = 1;
  }

  printf("Final shared array: ");
  for (int i = 0; i < ARRAY_SIZE; ++i) {
    printf("%d%s", shared_array[i], i == ARRAY_SIZE - 1 ? "\n" : " ");
  }
  pthread_mutex_destroy(&array_mutex);
  return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}

// Internal helper struct used only within the function to read raw ticks
typedef struct {
  unsigned long long user;
  unsigned long long nice;
  unsigned long long system;
  unsigned long long idle;
} cpu_ticks_t;

// Helper function to read raw ticks once from /proc/stat
cpu_ticks_t read_cpu_ticks(int cpu_num) {
  cpu_ticks_t ticks = {0, 0, 0, 0};
  FILE* fp = fopen("/proc/stat", "r");
  if (!fp) return ticks;

  char line[256];
  char target_cpu_str[16];
  snprintf(target_cpu_str, sizeof(target_cpu_str), "cpu%d", cpu_num);

  while (fgets(line, sizeof(line), fp)) {
    if (strncmp(line, target_cpu_str, strlen(target_cpu_str)) == 0 &&
        line[strlen(target_cpu_str)] == ' ') {
      sscanf(line, "%*s %llu %llu %llu %llu", &ticks.user, &ticks.nice,
             &ticks.system, &ticks.idle);
      break;
    }
  }
  fclose(fp);
  return ticks;
}

// Required function: computes and returns the current CPU usage percentage via
// delta sampling
double get_cpu_usage_percentage(int cpu_num) {
  // Take sample 1
  cpu_ticks_t t1 = read_cpu_ticks(cpu_num);

  // Wait for a short sampling window (e.g., 200 milliseconds)
  usleep(200000);

  // Take sample 2
  cpu_ticks_t t2 = read_cpu_ticks(cpu_num);

  unsigned long long total1 = t1.user + t1.nice + t1.system + t1.idle;
  unsigned long long active1 = t1.user + t1.nice + t1.system;

  unsigned long long total2 = t2.user + t2.nice + t2.system + t2.idle;
  unsigned long long active2 = t2.user + t2.nice + t2.system;

  unsigned long long total_delta = total2 - total1;
  unsigned long long active_delta = active2 - active1;

  if (total_delta == 0) return 0.0;

  // Return real-time percentage
  return ((double)active_delta / (double)total_delta) * 100.0;
}


int main() {
  
  return 0;
}