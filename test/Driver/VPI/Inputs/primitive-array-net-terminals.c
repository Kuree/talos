#include "sv_vpi_user.h"
#include <assert.h>

static vpiHandle terminal(const char *name, int index) {
  vpiHandle gate = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  assert(gate);
  if (vpi_get(vpiType, gate) == vpiGateArray)
    gate = vpi_handle_by_index(gate, index);
  assert(gate);
  vpiHandle terms = vpi_iterate(vpiPrimTerm, gate);
  assert(terms);
  vpiHandle out = vpi_scan(terms);
  assert(out && vpi_get(vpiDirection, out) == vpiOutput);
  assert(vpi_compare_objects(gate, vpi_handle(vpiPrimitive, out)));
  vpi_release_handle(terms);
  return out;
}

static void check(vpiHandle object, int expected) {
  s_vpi_value v = {.format = vpiScalarVal};
  vpi_get_value(object, &v);
  assert(!vpi_chk_error(0) && v.value.scalar == expected);
}

void check_terminals(int step) {
  vpiHandle pair = terminal("top.conditional_gate", 0);
  if (step == 2) {
    check(pair, vpiZ);
    return;
  }
  check(pair, vpi1);
  if (step == 0) {
    check(terminal("top.udp_cell", 0), vpi0);
    check(terminal("top.gates", 1), vpi1);
  }
  check(terminal("top.gates", 0), vpi0);
  vpiHandle array = vpi_handle_by_name("top.n", 0);
  PLI_INT32 indices[] = {step ? 2 : 1, step ? 1 : -1, 1};
  vpiHandle net = vpi_handle_by_multi_index(array, 3, indices);
  assert(net);
  check(net, step ? vpi1 : vpi0);
  s_vpi_value v = {.format = vpiScalarVal, .value.scalar = step ? vpi0 : vpi1};
  s_vpi_time delay = {.type = vpiSimTime, .low = 2};
  vpi_put_value(net, &v, step ? 0 : &delay,
                step ? vpiForceFlag : vpiTransportDelay);
  assert(!vpi_chk_error(0));
}
