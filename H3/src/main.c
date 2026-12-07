#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define NUM_THREADS 8
#define XOR_KEY 0x5A

// Stores the information required by each worker thread.
typedef struct {
  int thread_id;
  const unsigned char *base;
  size_t file_size;
  size_t start;
  size_t end;
  char decoded;
  size_t match_offset;
  size_t match_count;
} ThreadData;

// Searches the assigned segment and decodes matching tags.
static void *SearchSegment(void *arg) {
  ThreadData *data = arg;

  // Generate the tag using the thread index.
  char tag[] = "TAG_0:";
  tag[4] = (char)('0' + data->thread_id);

  size_t tag_len = strlen(tag);

  // Default values if no tag is found.
  data->decoded = '?';
  data->match_offset = 0;
  data->match_count = 0;

  for (size_t i = data->start; i < data->end; i++) {
    // Ensure the complete tag and encoded byte exist.
    if (data->file_size - i <= tag_len) {
      break;
    }

    // Compare mapped memory with the assigned tag.
    if (memcmp(data->base + i, tag, tag_len) == 0) {
      // Use the first match to decode the character.
      if (data->match_count == 0) {
        data->match_offset = i;
        data->decoded =
            (char)(data->base[i + tag_len] ^ XOR_KEY);
      }

      data->match_count++;
    }
  }

  // Print the thread's search summary.
  if (data->match_count > 0) {
    printf("Thread %d: range [%zu, %zu), tag %s, match offset %zu, "
           "decoded '%c', match count %zu\n",
           data->thread_id, data->start, data->end, tag,
           data->match_offset, data->decoded, data->match_count);
  } else {
    printf("Thread %d: range [%zu, %zu), tag %s, match offset none, "
           "decoded '%c', match count 0\n",
           data->thread_id, data->start, data->end, tag,
           data->decoded);
  }

  return NULL;
}

// Releases the mapping and file descriptor.
static int Cleanup(void *mapping, size_t file_size,
                   bool locked, int fd) {
  int status = EXIT_SUCCESS;

  // Unlock memory only if mlock() succeeded.
  if (locked && munlock(mapping, file_size) == -1) {
    perror("munlock");
    status = EXIT_FAILURE;
  }

  // Remove the memory mapping.
  if (munmap(mapping, file_size) == -1) {
    perror("munmap");
    status = EXIT_FAILURE;
  }

  // Close the file descriptor.
  if (close(fd) == -1) {
    perror("close");
    status = EXIT_FAILURE;
  }

  return status;
}

int main(int argc, char *argv[]) {
  // Validate the command-line argument.
  if (argc != 2) {
    fprintf(stderr, "Usage: %s <clues_file>\n", argv[0]);
    return EXIT_FAILURE;
  }

  // Open the clues file in read-only mode.
  int fd = open(argv[1], O_RDONLY | O_NONBLOCK);

  if (fd == -1) {
    perror("open");
    return EXIT_FAILURE;
  }

  // Obtain information about the opened file.
  struct stat file_info;

  if (fstat(fd, &file_info) == -1) {
    perror("fstat");
    close(fd);
    return EXIT_FAILURE;
  }

  // Verify that it is a non-empty regular file.
  if (!S_ISREG(file_info.st_mode) ||
      file_info.st_size <= 0 ||
      (uintmax_t)file_info.st_size > SIZE_MAX) {
    fprintf(stderr,
            "Input must be a non-empty regular file of valid size.\n");

    close(fd);
    return EXIT_FAILURE;
  }

  size_t file_size = (size_t)file_info.st_size;

  // Map the file into the process address space.
  void *mapping = mmap(NULL, file_size,
                       PROT_READ, MAP_PRIVATE, fd, 0);

  if (mapping == MAP_FAILED) {
    perror("mmap");
    close(fd);
    return EXIT_FAILURE;
  }

  // Attempt to lock the mapped pages in physical memory.
  bool locked = (mlock(mapping, file_size) == 0);

  if (!locked) {
    perror("mlock (continuing without memory locking)");
  }

  // Declare the worker threads and their associated data.
  pthread_t threads[NUM_THREADS];
  ThreadData data[NUM_THREADS];

  size_t segment_size = file_size / NUM_THREADS;
  int created = 0;

  // Configure and create each worker thread.
  for (int i = 0; i < NUM_THREADS; i++) {
    data[i].thread_id = i;
    data[i].base = mapping;
    data[i].file_size = file_size;

    data[i].start = (size_t)i * segment_size;

    // Assign any remaining bytes to the final thread.
    data[i].end = (i == NUM_THREADS - 1)
                      ? file_size
                      : (size_t)(i + 1) * segment_size;

    int result = pthread_create(&threads[i], NULL,
                                SearchSegment, &data[i]);

    if (result != 0) {
      fprintf(stderr, "pthread_create: %s\n",
              strerror(result));
      break;
    }

    created++;
  }

  // Wait for every successfully created thread.
  for (int i = 0; i < created; i++) {
    int result = pthread_join(threads[i], NULL);

    if (result != 0) {
      fprintf(stderr, "pthread_join: %s\n",
              strerror(result));

      // A worker may still be accessing mapped memory.
      // Process termination will release its resources.
      exit(EXIT_FAILURE);
    }
  }

  // Reject incomplete thread creation.
  if (created != NUM_THREADS) {
    Cleanup(mapping, file_size, locked, fd);
    return EXIT_FAILURE;
  }

  // Assemble the message in thread-index order.
  char message[NUM_THREADS + 1];

  for (int i = 0; i < NUM_THREADS; i++) {
    message[i] = data[i].decoded;
  }

  // Terminate the string.
  message[NUM_THREADS] = '\0';

  // Print the final decoded message.
  printf("Decoded message: %s\n", message);

  // Release all acquired resources.
  return Cleanup(mapping, file_size, locked, fd);
}