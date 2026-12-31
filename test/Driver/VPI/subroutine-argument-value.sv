// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/read.c -o %t/read.so
// RUN: talos -O0 --vpi=read %t/top.sv %t/read.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/read.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --two-state --vpi=full %t/top.sv %t/read.so -o %t/two && %t/two | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/read.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/read.so -o %t/bc && %t/bc | FileCheck %s

// A static function that only HDL calls keeps its arguments and return value in
// private copies (13.4.2). VPI finds these objects and their parts, but reading
// or writing one is an error (38.15, 38.16, 38.34), never an old value. A
// variable of the function, a named argument and the arguments of a task that
// uses them have their values.
// CHECK: top.f.s type 612 size 32: [[NO:the value of an argument or return variable of this function or task is not available]]
// CHECK-NEXT: top.f.v[3] type 49 size 1: [[NO]]
// CHECK-NEXT: top.f.u.b type 612 size 32: [[NO]]
// CHECK-NEXT: top.f.p.h type 620 size 4: [[NO]]
// CHECK-NEXT: top.f.a[1] type 612 size 32: [[NO]]
// CHECK-NEXT: top.f.str type 616 size -1: [[NO]]
// CHECK-NEXT: top.f.f type 612 size 32: [[NO]]
// CHECK-NEXT: top.g.n type 612 size 32: 6
// CHECK-NEXT: top.g.sum type 612 size 32: 5
// CHECK-NEXT: top.t.i type 612 size 32: 8
// CHECK-NEXT: top.t.o type 612 size 32: 9
// CHECK-NEXT: array: [[NO]]
// CHECK-NEXT: arguments 6 null 0
// CHECK-NEXT: put: {{VPI mutation requires --vpi=full|an argument or return variable of this function or task cannot be written}}
// CHECK-NEXT: result 52 6

//--- top.sv
module top;
  typedef struct { int a, b; } pair;
  typedef struct packed { bit [3:0] h, l; } byte_t;
  import "DPI-C" context function void look();
  pair u;
  int a[2], r, o;
  function int f(input int s, logic [7:0] v, pair u, byte_t p, int a[2],
                 string str);
    s += 2;
    return s + v + u.b + p.h + a[1] + str.len();
  endfunction
  function int g(input int n);
    int sum;
    sum += n;
    n++;
    return n;
  endfunction
  task t(input int i, output int o);
    i++;
    o = i + 1;
  endtask
  initial begin
    u.b = 3;
    a[1] = 4;
    r = f(10, 8'd30, u, 8'h12, a, "ab");
    o = g(5);
    t(7, o);
    look();
    $display("result %0d %0d", r, g.n);
  end
endmodule

//--- read.c
#include <sv_vpi_user.h>
#include <vpi_user.h>

static void show(char *name) {
  vpiHandle object = vpi_handle_by_name(name, 0);
  s_vpi_value value = {.format = vpiObjTypeVal};
  s_vpi_error_info error;
  vpi_printf("%s type %d size %d: ", name, vpi_get(vpiType, object),
             vpi_get(vpiSize, object));
  vpi_get_value(object, &value);
  if (vpi_chk_error(&error))
    vpi_printf("%s\n", error.message);
  else
    vpi_printf("%d\n", value.value.integer);
}

void look(void) {
  static char *names[] = {"top.f.s",    "top.f.v[3]", "top.f.u.b", "top.f.p.h",
                          "top.f.a[1]", "top.f.str",  "top.f.f",   "top.g.n",
                          "top.g.sum",  "top.t.i",    "top.t.o"};
  for (unsigned i = 0; i != sizeof(names) / sizeof(names[0]); ++i)
    show(names[i]);

  s_vpi_error_info error;
  PLI_INT32 first = 0;
  s_vpi_arrayvalue array = {.format = vpiIntVal};
  vpi_get_value_array(vpi_handle_by_name("top.f.a", 0), &array, &first, 2);
  vpi_printf("array: %s\n", vpi_chk_error(&error) ? error.message : "read");

  // A walk over the arguments finds each of them.
  int count = 0, null = 0;
  vpiHandle arguments =
      vpi_iterate(vpiIODecl, vpi_handle_by_name("top.f", 0));
  for (vpiHandle argument; (argument = vpi_scan(arguments)); ++count)
    null += !vpi_handle(vpiExpr, argument);
  vpi_printf("arguments %d null %d\n", count, null);

  s_vpi_value value = {.format = vpiIntVal, .value.integer = 77};
  vpi_put_value(vpi_handle_by_name("top.f.s", 0), &value, 0, vpiNoDelay);
  vpi_printf("put: %s\n", vpi_chk_error(&error) ? error.message : "written");
}
