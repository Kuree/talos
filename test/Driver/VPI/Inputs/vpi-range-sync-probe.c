// Reads design state through VPI while the runtime keeps its state planes
// apart from the generated ones: after the first VPI mutation (+mutate, a
// put at time 12, or +puts, puts at 12, 32 and 52) or while a cbNextSimTime
// registration is live (+lease=N, N callbacks from time 12). Every 10 time
// units from time 16, and at each lease callback, prints the tb signals
// +show names.
#include "vpi_user.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static char shown[256];

static vpiHandle named(const char *name) {
  char path[64] = "tb.";
  strncat(path, name, sizeof(path) - 4);
  vpiHandle handle = vpi_handle_by_name(path, 0);
  assert(handle);
  return handle;
}

static void sample(const char *label) {
  s_vpi_time now = {.type = vpiSimTime};
  vpi_get_time(0, &now);
  vpi_printf("%s t=%u", label, now.low);
  char names[sizeof(shown)];
  strcpy(names, shown);
  for (char *name = strtok(names, ","); name; name = strtok(0, ",")) {
    s_vpi_value value = {.format = vpiHexStrVal};
    vpi_get_value(named(name), &value);
    assert(!vpi_chk_error(0));
    vpi_printf(" %s=%s", name, value.value.str);
  }
  vpi_printf("\n");
}

static void after(unsigned delay, PLI_INT32 (*callback)(p_cb_data)) {
  s_vpi_time time = {.type = vpiSimTime, .low = delay};
  s_cb_data data = {.reason = cbAfterDelay, .cb_rtn = callback, .time = &time};
  assert(vpi_register_cb(&data));
}

static PLI_INT32 periodic(p_cb_data data) {
  sample("vpi");
  after(10, periodic);
  return 0;
}

static int puts, putLimit = 3;

static PLI_INT32 put(p_cb_data data) {
  int value = 0x5a + puts;
  s_vpi_value bits = {.format = vpiIntVal, .value.integer = value};
  vpi_put_value(named("in"), &bits, 0, vpiNoDelay);
  assert(!vpi_chk_error(0));
  vpi_printf("put in=%x\n", value);
  if (++puts < putLimit)
    after(20, put);
  return 0;
}

static int leases, leaseLimit;

static PLI_INT32 lease(p_cb_data data) {
  if (leases)
    sample("next");
  if (leases++ == leaseLimit)
    return 0;
  static s_vpi_time time = {.type = vpiSimTime};
  s_cb_data next = {.reason = cbNextSimTime, .cb_rtn = lease, .time = &time};
  assert(vpi_register_cb(&next));
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  s_vpi_vlog_info args;
  assert(vpi_get_vlog_info(&args));
  for (int i = 0; i < args.argc; ++i) {
    if (!strncmp(args.argv[i], "+show=", 6))
      strncpy(shown, args.argv[i] + 6, sizeof(shown) - 1);
    else if (!strcmp(args.argv[i], "+mutate"))
      after(12, put), putLimit = 1;
    else if (!strcmp(args.argv[i], "+puts"))
      after(12, put);
    else if (!strncmp(args.argv[i], "+lease=", 7))
      after(12, lease), leaseLimit = atoi(args.argv[i] + 7);
  }
  after(16, periodic);
  return 0;
}

static void install(void) {
  s_cb_data data = {.reason = cbStartOfSimulation, .cb_rtn = start};
  assert(vpi_register_cb(&data));
}

void (*vlog_startup_routines[])(void) = {install, 0};
