"""Exercise the real small request function with synthetic relocated ELF callbacks."""
import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "lib/elf_loader/src/esp_elf.c").read_text()
begin = source.index("int esp_elf_request(esp_elf_t *elf,")
end = source.index("/**\n * @brief Execute ELF finalizers", begin)
prelude = """
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdbool.h>
typedef struct {
  int (*entry)(int, char **);
  bool lifecycle_busy, fini_done, init_done, init_reverse;
  int preinit_array, preinit_count, init_array, init_count;
} esp_elf_t;
static int lifecycle_calls;
static void esp_elf_run_lifecycle_array(int a, int b, bool n) {
  (void)a; (void)b; (void)n;
  ++lifecycle_calls;
}
int esp_elf_request_result(esp_elf_t *, int, int, char **, int *);
"""
cases = """
static int next = 42;
static int entry(int argc, char **argv) {
  assert(argc == 2 && argv[2] == NULL && argv[0][0]=='k' && argv[1][0]=='s');
  return next;
}
int main(void) {
  esp_elf_t e = {.entry = entry};
  char *args[] = {"komugiram", "stopwatch", NULL};
  int code = -333;
  assert(esp_elf_request(NULL, 0, 2, args) == -EINVAL);
  assert(esp_elf_request(&e, 0, 2, args) == 0 && lifecycle_calls == 2);
  for (next=42; next<=45; ++next) {
    assert(esp_elf_request_result(&e, 0, 2, args, &code) == 0);
    assert(code == next && lifecycle_calls == 2);
  }
  e.lifecycle_busy = true;
  assert(esp_elf_request_result(&e, 0, 2, args, &code) == -EBUSY && code == 45);
  e.lifecycle_busy = false; e.fini_done = true;
  assert(esp_elf_request_result(&e, 0, 2, args, &code) == -EINVAL && code == 45);
  e.fini_done = false; e.entry = NULL;
  assert(esp_elf_request_result(&e, 0, 2, args, &code) == -EINVAL && code == 45);
}
"""
with tempfile.TemporaryDirectory() as d:
    src = Path(d) / "test.c"
    src.write_text(prelude + source[begin:end] + cases)
    binary = Path(d) / "test"
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-fsanitize=address,undefined",
                    "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror", str(src), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
