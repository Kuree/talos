// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/top.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full %t/top.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full --execution-tier=bytecode %t/top.sv %t/plugin.so -o %t/bytecode
// RUN: %t/bytecode | FileCheck %s --match-full-lines

// Updates of a class property keep their places among those of variables that
// generated code assigns, also if they were given a delay. A VPI client that
// begins to watch the variables after the assignments sees the order
// (IEEE 1800-2023 4.6(b), 10.4.2).

// Generated code, the runtime, and then the runtime's assignment of a variable.
// CHECK: a: property=0 last=0
// CHECK-NEXT: last: property=1 last=1
// CHECK-NEXT: 2: a=1 property=1 last=1
// The runtime, and then generated code.
// CHECK-NEXT: b: property=2 last=1
// CHECK-NEXT: 4: b=1 property=2 last=1
// The runtime with a delay, and then generated code when the delay ends.
// CHECK-NEXT: c: property=3 last=1
// CHECK-NEXT: 6: c=1 property=3 last=1

//--- top.sv
module top;
  class C;
    int property_ = 0;
  endclass
  C object = new;
  bit clk, watch, a, b, c, last;
  bit start_a, start_b, start_c, done_a, ask, done;
  always #50 clk = ~clk;
  assert property (@(posedge clk) 1);
  // Enough work for generated code that the design gets a compiled schedule.
  int count;
  always @(posedge clk) begin
    if (count[0]) count <= count * 3 + 1;
    if (count[1]) count <= count * 4 + 1;
    if (count[2]) count <= count * 5 + 1;
    if (count[3]) count <= count * 6 + 1;
    if (count[4]) count <= count * 7 + 1;
    if (count[5]) count <= count * 8 + 1;
    if (count[6]) count <= count * 9 + 1;
    if (count[7]) count <= count * 10 + 1;
    if (count[8]) count <= count * 11 + 1;
    if (count[9]) count <= count * 12 + 1;
    if (count[10]) count <= count * 13 + 1;
    if (count[11]) count <= count * 14 + 1;
  end
  // Generated code.
  always @(posedge start_a) begin
    a <= 1;
    done_a = 1;
  end
  always @(posedge start_b) begin
    b <= 1;
    watch = 0;
  end
  always @(posedge start_c) begin
    c <= 1;
    watch = 1;
  end
  // The runtime.
  initial begin
    wait (done_a);
    object.property_ <= 1;
    last <= 1;
    watch = 1;
    wait (ask);
    object.property_ <= 2;
    done = 1;
    #1 object.property_ <= #1 3;
  end
  initial begin
    #1 start_a = 1;
    #1 $display("%0t: a=%b property=%0d last=%b", $time, a, object.property_,
                last);
    #1 ask = 1;
    wait (done);
    start_b = 1;
    #1 $display("%0t: b=%b property=%0d last=%b", $time, b, object.property_,
                last);
    #1 start_c = 1;
    #1 $display("%0t: c=%b property=%0d last=%b", $time, c, object.property_,
                last);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"

static s_vpi_time time = {vpiSuppressTime};
static s_vpi_value none = {vpiSuppressVal};
static vpiHandle watches[4];

static int get(vpiHandle object) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(object, &value);
  return (int)value.value.integer;
}

static PLI_INT32 changed(p_cb_data data) {
  vpiHandle object =
      vpi_handle(vpiClassObj, vpi_handle_by_name("top.object", 0));
  vpiHandle property = vpi_scan(vpi_iterate(vpiVariables, object));
  int last = get(vpi_handle_by_name("top.last", 0));
  int number = get(property);
  vpi_printf("%s: property=%d last=%d\n", data->user_data, number, last);
  return 0;
}

static void watch(int index, char *path, char *name) {
  s_cb_data data = {cbValueChange, changed, vpi_handle_by_name(path, 0), &time,
                    &none, 0, name};
  watches[index] = vpi_register_cb(&data);
}

// The client watches from the last assignment of a time step to the end of it.
static PLI_INT32 stop(p_cb_data unused) {
  for (int index = 0; index != 4; ++index)
    vpi_remove_cb(watches[index]);
  return 0;
}

static PLI_INT32 begin(p_cb_data unused) {
  static s_vpi_time now = {vpiSimTime};
  s_cb_data data = {cbReadOnlySynch, stop, 0, &now};
  watch(0, "top.a", "a");
  watch(1, "top.b", "b");
  watch(2, "top.c", "c");
  watch(3, "top.last", "last");
  vpi_register_cb(&data);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  s_cb_data data = {cbValueChange, begin, vpi_handle_by_name("top.watch", 0),
                    &time, &none};
  vpi_register_cb(&data);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
