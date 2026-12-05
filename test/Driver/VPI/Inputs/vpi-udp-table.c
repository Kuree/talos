#include "sv_vpi_user.h"
#include "svdpi.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static vpiHandle named(const char *name) {
  vpiHandle handle = vpi_handle_by_name((PLI_BYTE8 *)name, NULL);
  assert(handle);
  return handle;
}

static int scalar(vpiHandle handle) {
  s_vpi_value value = {.format = vpiScalarVal};
  vpi_get_value(handle, &value);
  return value.value.scalar;
}

static void check_row(vpiHandle row, const char *text, int symbols,
                      const uint32_t *words) {
  assert(row && vpi_get(vpiType, row) == vpiTableEntry);
  assert(vpi_get(vpiSize, row) == symbols);
  s_vpi_value value = {.format = vpiStringVal};
  vpi_get_value(row, &value);
  assert(value.value.str && strcmp(value.value.str, text) == 0);
  value.format = vpiVectorVal;
  vpi_get_value(row, &value);
  assert(value.value.vector);
  for (int i = 0; i < (symbols + 3) / 4; ++i) {
    assert((uint32_t)value.value.vector[i].aval == words[2 * i]);
    assert((uint32_t)value.value.vector[i].bval == words[2 * i + 1]);
  }
  puts(text);
}

void inspect_udp(svBit after_edge) {
  vpiHandle seq = named("top.seq");
  vpiHandle terms = vpi_iterate(vpiPrimTerm, seq);
  vpiHandle output = vpi_scan(terms);
  assert(output && vpi_get(vpiTermIndex, output) == 0);
  assert(vpi_get(vpiDirection, output) == vpiOutput);
  assert(scalar(seq) == after_edge && scalar(output) == after_edge);
  assert(scalar(named("top.q")) == vpi0);
  vpi_free_object(terms);
  if (after_edge) {
    puts("edge output=1 resolved net=0");
    return;
  }
  puts("initial output=0");
  vpiHandle array = named("top.copies_i");
  vpiHandle first = vpi_handle_by_index(array, 3);
  vpiHandle last = vpi_handle_by_index(array, 2);
  assert(first && last && !vpi_compare_objects(first, last));
  assert(scalar(first) == vpi1 && scalar(last) == vpi1);
  vpiHandle comb = vpi_handle(vpiUdpDefn, first);
  vpiHandle def = vpi_handle(vpiUdpDefn, seq);
  assert(comb && def &&
         vpi_compare_objects(comb, vpi_handle(vpiUdpDefn, last)));
  assert(vpi_get(vpiPrimType, first) == vpiCombPrim);
  assert(vpi_get(vpiPrimType, seq) == vpiSeqPrim);
  assert(vpi_get(vpiPrimType, comb) == vpiCombPrim);
  assert(vpi_get(vpiPrimType, def) == vpiSeqPrim);
  assert(strcmp(vpi_get_str(vpiDefName, def), "seq_udp") == 0);
  assert(!vpi_get(vpiProtected, def));
  assert(vpi_get(vpiSize, comb) == 1 && vpi_get(vpiSize, def) == 4);
  assert(!vpi_handle(vpiInitial, comb));
  vpiHandle initial = vpi_handle(vpiInitial, def);
  assert(initial && vpi_get(vpiType, initial) == vpiInitial);

  const char *const ports[] = {"q", "clk", "d", "a", "b"};
  vpiHandle ios = vpi_iterate(vpiIODecl, def);
  assert(ios);
  for (int i = 0; i < 5; ++i) {
    vpiHandle io = vpi_scan(ios);
    assert(io && strcmp(vpi_get_str(vpiName, io), ports[i]) == 0);
    assert(vpi_get(vpiDirection, io) == (i ? vpiInput : vpiOutput));
    assert(vpi_compare_objects(def, vpi_handle(vpiUdpDefn, io)));
  }
  assert(!vpi_scan(ios));

  unsigned seen = 0;
  vpiHandle definitions = vpi_iterate(vpiUdpDefn, NULL);
  assert(definitions);
  for (vpiHandle next; (next = vpi_scan(definitions));) {
    const char *name = vpi_get_str(vpiDefName, next);
    assert(name);
    if (!strcmp(name, "unused_udp"))
      seen |= 1;
    else if (vpi_compare_objects(next, def))
      seen |= 2;
    else if (vpi_compare_objects(next, comb))
      seen |= 4;
    else
      assert(0);
  }
  assert(seen == 7);

  vpiHandle rows = vpi_iterate(vpiTableEntry, comb);
  assert(rows);
  check_row(vpi_scan(rows), "0:0", 2, (uint32_t[]){0x30003000, 0});
  check_row(vpi_scan(rows), "1:1", 2, (uint32_t[]){0x31003100, 0});
  assert(!vpi_scan(rows));
  rows = vpi_iterate(vpiTableEntry, def);
  assert(rows);
  check_row(vpi_scan(rows), "(01)1??:?:1", 6,
            (uint32_t[]){0x30313100, 0x3f003f00, 0x3f003100, 0});
  check_row(vpi_scan(rows), "(x?)???:?:-", 6,
            (uint32_t[]){0x783f3f00, 0x3f003f00, 0x3f002d00, 0});
  assert(!vpi_scan(rows));
}
