#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_TERMS 45
#define FILE_NAME "fibonacci.bin"

// Converts a string into an integer within a valid range.
static int ParseNumber(const char *text, int min,
                       int max, int *result) {
  char *end;
  errno = 0;

  long value = strtol(text, &end, 10);

  // Reject invalid numbers and conversion errors.
  if (errno != 0 || end == text) {
    return -1;
  }

  // Allow the newline produced by fgets().
  if (*end == '\n') {
    end++;
  }

  // Reject extra characters and out-of-range values.
  if (*end != '\0' || value < min || value > max) {
    return -1;
  }

  *result = (int)value;
  return 0;
}


// Generates and writes Fibonacci terms to a binary file.
static int GenerateFibonacci(int num_terms) {
  int fd = open(FILE_NAME,
                O_WRONLY | O_CREAT | O_TRUNC,
                0644);

  if (fd == -1) {
    perror("Error opening binary file");
    return -1;
  }

  uint64_t a = 0;
  uint64_t b = 1;

  for (int i = 0; i < num_terms; i++) {
    // Write the current Fibonacci term as 8 raw bytes.
    ssize_t bytes_written = write(fd, &a, sizeof(a));

    if (bytes_written != (ssize_t)sizeof(a)) {
      if (bytes_written == -1) {
        perror("Error writing Fibonacci term");
      } else {
        fprintf(stderr, "Incomplete write\n");
      }

      close(fd);
      return -1;
    }

    // Calculate the next Fibonacci term.
    uint64_t next = a + b;
    a = b;
    b = next;
  }

  if (close(fd) == -1) {
    perror("Error closing binary file");
    return -1;
  }

  return 0;
}

// Checks the file size and verifies every Fibonacci term.
static int VerifyFibonacci(int num_terms) {
  struct stat file_info;

  if (stat(FILE_NAME, &file_info) == -1) {
    perror("Error getting file information");
    return -1;
  }

  off_t expected_size = (off_t)num_terms * sizeof(uint64_t);

  if (file_info.st_size != expected_size) {
    fprintf(stderr, "File size discrepancy\n");
    return -1;
  }

  int fd = open(FILE_NAME, O_RDONLY);

  if (fd == -1) {
    perror("Error opening file for verification");
    return -1;
  }

  uint64_t previous_two = 0;
  uint64_t previous_one = 0;
  uint64_t current;

  for (int i = 0; i < num_terms; i++) {
    ssize_t bytes_read = read(fd, &current, sizeof(current));

    if (bytes_read != (ssize_t)sizeof(current)) {
      if (bytes_read == -1) {
        perror("Error reading Fibonacci term");
      } else {
        fprintf(stderr, "Incomplete record at index %d\n", i);
      }

      close(fd);
      return -1;
    }

    // Check the initial terms and Fibonacci recurrence.
    uint64_t expected;

    if (i == 0) {
      expected = 0;
    } else if (i == 1) {
      expected = 1;
    } else {
      expected = previous_two + previous_one;
    }

    if (current != expected) {
      fprintf(stderr, "Fibonacci mismatch at index %d\n", i);
      close(fd);
      return -1;
    }

    previous_two = previous_one;
    previous_one = current;
  }

  if (close(fd) == -1) {
    perror("Error closing verification file");
    return -1;
  }

  printf("Generated and verified %d terms (%jd bytes) in %s.\n",
         num_terms, (intmax_t)file_info.st_size, FILE_NAME);

  return 0;
}

// Reads a single Fibonacci term using direct file positioning.
static int QueryFibonacci(int index) {
  int fd = open(FILE_NAME, O_RDONLY);

  if (fd == -1) {
    perror("Error opening file for query");
    return -1;
  }

  // Calculate the byte position of the requested term.
  off_t offset = (off_t)index * sizeof(uint64_t);

  // Move directly to the requested position.
  if (lseek(fd, offset, SEEK_SET) == (off_t)-1) {
    perror("Error positioning file offset");
    close(fd);
    return -1;
  }

  uint64_t value;

  // Read only the requested 8-byte record.
  ssize_t bytes_read = read(fd, &value, sizeof(value));

  if (bytes_read != (ssize_t)sizeof(value)) {
    if (bytes_read == -1) {
      perror("Error reading queried term");
    } else {
      fprintf(stderr, "Incomplete queried record\n");
    }

    close(fd);
    return -1;
  }

  if (close(fd) == -1) {
    perror("Error closing query file");
    return -1;
  }

  printf("Term at index %d (offset %jd bytes) = %" PRIu64 "\n",
         index, (intmax_t)offset, value);

  return 0;
}


int main(int argc, char *argv[]) {
  int num_terms;

  // Validate the number of command-line arguments.
  if (argc != 2) {
    fprintf(stderr, "Usage: %s <num_terms>\n", argv[0]);
    return EXIT_FAILURE;
  }

  // Validate the number of Fibonacci terms.
  if (ParseNumber(argv[1], 1, MAX_TERMS, &num_terms) == -1) {
    fprintf(stderr, "Number of terms must be between 1 and %d.\n",
            MAX_TERMS);
    return EXIT_FAILURE;
  }

  // Generate the binary file.
  if (GenerateFibonacci(num_terms) == -1) {
    return EXIT_FAILURE;
  }

  // Verify file size and recurrence.
  if (VerifyFibonacci(num_terms) == -1) {
    return EXIT_FAILURE;
  }

  // Request the index from the user.
  printf("Which term index do you want to query (0..%d)? ",
         num_terms - 1);

  fflush(stdout);

  char input[128];
  int index;

  // Read and validate the requested index.
  if (fgets(input, sizeof(input), stdin) == NULL ||
      (strchr(input, '\n') == NULL && !feof(stdin)) ||
      ParseNumber(input, 0, num_terms - 1, &index) == -1) {
    fprintf(stderr, "Invalid index. Enter a number from 0 to %d.\n",
            num_terms - 1);
    return EXIT_FAILURE;
  }

  // Retrieve the requested Fibonacci term.
  if (QueryFibonacci(index) == -1) {
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}