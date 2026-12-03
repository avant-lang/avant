/* Runs a target of this directory over files without libFuzzer: each
 * argument is a file or a directory of files (a corpus), each file one
 * input. Prints the count; a failed property aborts with its reason. */
#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static long count;

static void one(const char *path) {
  FILE *f = fopen(path, "rb");
  unsigned char *buf;
  long n;
  if (!f) {
    fprintf(stderr, "replay: cannot read %s\n", path);
    exit(2);
  }
  fseek(f, 0, SEEK_END);
  n = ftell(f);
  fseek(f, 0, SEEK_SET);
  buf = (unsigned char *)malloc(n > 0 ? (size_t)n : 1);
  if (!buf || (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n)) {
    fprintf(stderr, "replay: cannot read %s\n", path);
    exit(2);
  }
  fclose(f);
  LLVMFuzzerTestOneInput(buf, (size_t)n);
  free(buf);
  count++;
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

int main(int argc, char **argv) {
  int i;
  for (i = 1; i < argc; i++) {
    struct stat st;
    if (stat(argv[i], &st) != 0) {
      fprintf(stderr, "replay: no such file: %s\n", argv[i]);
      return 2;
    }
    if (S_ISDIR(st.st_mode)) {
      DIR *d = opendir(argv[i]);
      struct dirent *e;
      char **names = NULL;
      size_t nn = 0, cap = 0, k;
      while (d && (e = readdir(d))) {
        if (e->d_name[0] == '.') { continue; }
        if (nn == cap) {
          cap = cap ? cap * 2 : 64;
          names = (char **)realloc(names, cap * sizeof(*names));
        }
        names[nn] = (char *)malloc(strlen(argv[i]) + strlen(e->d_name) + 2);
        sprintf(names[nn], "%s/%s", argv[i], e->d_name);
        nn++;
      }
      if (d) { closedir(d); }
      qsort(names, nn, sizeof(*names), by_name);
      for (k = 0; k < nn; k++) {
        one(names[k]);
        free(names[k]);
      }
      free(names);
    } else {
      one(argv[i]);
    }
  }
  printf("replayed %ld inputs\n", count);
  return 0;
}
