#include "sv_vpi_user.h"
#include <cstdio>
#include <cstdlib>
#include <new>

// While `failing`, every allocation fails, as it does when memory runs out.
static bool failing;
void *operator new(std::size_t size) {
  void *memory = failing ? nullptr : std::malloc(size ? size : 1);
  if (!memory)
    throw std::bad_alloc();
  return memory;
}
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }

static vpiHandle gate;

static void put(PLI_UINT32 rise, PLI_UINT32 fall, bool append) {
  s_vpi_time times[2] = {{vpiSimTime, 0, rise, 0}, {vpiSimTime, 0, fall, 0}};
  s_vpi_delay delays = {times, 2, vpiSimTime, 0, append, 0};
  vpi_put_delays(gate, &delays);
}

static void report(const char *when) {
  s_vpi_time times[3] = {{vpiSimTime}, {vpiSimTime}, {vpiSimTime}};
  s_vpi_delay delays = {times, 3, vpiSimTime, 0, 0, 0};
  vpi_get_delays(gate, &delays);
  std::printf("%s rise=%u fall=%u turnoff=%u\n", when, times[0].low,
              times[1].low, times[2].low);
}

// Give the gate delays, then append to them twice: first while allocation
// fails, then again.
extern "C" void put_with_failure() {
  gate = vpi_handle_by_name((PLI_BYTE8 *)"top.g", 0);
  put(3, 3, false);
  std::printf("put error=%d\n", vpi_chk_error(0));
  failing = true;
  put(2, 2, true);
  failing = false;
  std::printf("failed append error=%d\n", vpi_chk_error(0) != 0);
  report("after failure");
  put(2, 2, true);
  std::printf("append error=%d\n", vpi_chk_error(0));
  report("after append");
}
