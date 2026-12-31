// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=full %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/o3 && %t/o3 | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %t/top.sv %t/watch.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic --vpi=full %t/top.sv %t/watch.so -o %t/gen && %t/gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// VPI reads, writes and watches an argument that the body of a static function
// or task does not name, and a return variable that the body names or can
// return the old value of (IEEE 1800-2023 13.4.1, 13.4.2, 37.41). A return
// statement changes this variable, too. Where the body has a private copy,
// which `only` and the argument x of `unused` have, each access is an error
// (38.15, 38.34, 38.36.1).
// CHECK: watch top.blank.blank{{$}}
// CHECK-NEXT: watch top.unused.u{{$}}
// CHECK-NEXT: watch top.unused.x refused{{$}}
// CHECK-NEXT: watch top.unusedo.u{{$}}
// CHECK-NEXT: watch top.tk.u{{$}}
// CHECK-NEXT: watch top.over.over{{$}}
// CHECK-NEXT: watch top.part.part{{$}}
// CHECK-NEXT: watch top.only.only refused{{$}}
// CHECK-NEXT: cb top.unused.u 2
// CHECK-NEXT: cb top.tk.u 3
// CHECK-NEXT: cb top.over.over 8
// CHECK-NEXT: cb top.over.over 12
// CHECK-NEXT: cb top.part.part 4
// CHECK-NEXT: top.blank.blank 0
// CHECK-NEXT: top.unused.u 2
// CHECK-NEXT: top.unused.x refused
// CHECK-NEXT: top.unusedo.u 0
// CHECK-NEXT: top.tk.u 3
// CHECK-NEXT: top.over.over 12
// CHECK-NEXT: top.part.part 4
// CHECK-NEXT: top.only.only refused
// CHECK-NEXT: put top.blank.blank{{$}}
// CHECK-NEXT: put top.unusedo.u{{$}}
// CHECK-NEXT: put top.part.part{{$}}
// CHECK-NEXT: put top.only.only refused{{$}}
// CHECK-NEXT: cb top.blank.blank 37
// CHECK-NEXT: cb top.unusedo.u 38
// CHECK-NEXT: cb top.part.part 39
// CHECK-NEXT: 37
// CHECK-NEXT: 39
// CHECK-NEXT: 38
// CHECK-NEXT: cb top.over.over 9
// CHECK-NEXT: cb top.over.over 14
// CHECK-NEXT: top.blank.blank 37
// CHECK-NEXT: top.unused.u 2
// CHECK-NEXT: top.unused.x refused
// CHECK-NEXT: top.unusedo.u 38
// CHECK-NEXT: top.tk.u 3
// CHECK-NEXT: top.over.over 14
// CHECK-NEXT: top.part.part 39
// CHECK-NEXT: top.only.only refused

//--- top.sv
module top;
  import "DPI-C" context function void arm();
  import "DPI-C" context function void dep();
  import "DPI-C" context function void look();
  int r, o;
  function int blank(); endfunction
  function int unused(input int x, input int u); unused = x; endfunction
  function int unusedo(input int x, output int u); unusedo = x; endfunction
  task tk(input int x, input int u); if (x > 3) o = x; endtask
  function int over(input int x); over = x+2; return x*2; endfunction
  function int part(input int x); if (x != 0) return x; endfunction
  function int only(input int x); return x+1; endfunction
  initial begin
    arm();
    #1 r = unused(1, 2); tk(1, 3); r = over(6); r = part(4); r = only(4); r = unusedo(4, o);
    #1 look(); dep();
    r = blank(); $display("%0d", r);
    r = part(0); $display("%0d", r);
    r = unusedo(4, o); $display("%0d", o);
    r = over(7);
    #1 look();
  end
endmodule

//--- watch.c
#include <sv_vpi_user.h>
#include <vpi_user.h>

// Ends the line, with a note if VPI refused the access.
static int refused(void) {
  int error = vpi_chk_error(0);
  if (error)
    vpi_printf(" refused\n");
  return error;
}

static void show(char *name) {
  s_vpi_value value = {.format = vpiIntVal};
  vpi_printf("%s", name);
  vpi_get_value(vpi_handle_by_name(name, 0), &value);
  if (!refused())
    vpi_printf(" %d\n", value.value.integer);
}

static void put(char *name, int integer) {
  s_vpi_value value = {.format = vpiIntVal, .value.integer = integer};
  vpi_printf("put %s", name);
  vpi_put_value(vpi_handle_by_name(name, 0), &value, 0, vpiNoDelay);
  if (!refused())
    vpi_printf("\n");
}

static PLI_INT32 change(p_cb_data data) {
  vpi_printf("cb %s %d\n", data->user_data, data->value->value.integer);
  return 0;
}

static void watch(char *name) {
  static s_vpi_time time = {.type = vpiSuppressTime};
  static s_vpi_value value = {.format = vpiIntVal};
  s_cb_data data = {.reason = cbValueChange,
                    .cb_rtn = change,
                    .obj = vpi_handle_by_name(name, 0),
                    .time = &time,
                    .value = &value,
                    .user_data = name};
  vpi_printf("watch %s", name);
  vpi_register_cb(&data);
  if (!refused())
    vpi_printf("\n");
}

static char *names[] = {"top.blank.blank", "top.unused.u",  "top.unused.x",
                        "top.unusedo.u",   "top.tk.u",      "top.over.over",
                        "top.part.part",   "top.only.only"};

void arm(void) {
  for (int i = 0; i != 8; ++i)
    watch(names[i]);
}

void look(void) {
  for (int i = 0; i != 8; ++i)
    show(names[i]);
}

void dep(void) {
  put("top.blank.blank", 37);
  put("top.unusedo.u", 38);
  put("top.part.part", 39);
  put("top.only.only", 40);
}
