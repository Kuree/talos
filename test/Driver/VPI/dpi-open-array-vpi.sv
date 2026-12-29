// RUN: %split-file %s %t
// RUN: %target_clang %target_pic -c %t/dpi.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --vpi=read %t/top.sv %t.o -o %t.read
// RUN: %t.read | FileCheck %s
// RUN: talos --std=1800-2023 --vpi=full %t/top.sv %t.o -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: talos --std=1800-2023 --vpi=full --execution-tier=bytecode %t/top.sv %t.o -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 35.5.6.1, 35.6, 37.13, 37.41: DPI imports with open-array
// formal arguments work under --vpi=read and --vpi=full (native and bytecode),
// and preserve IODecl/typespec reflection without leaking an unbound open-array
// type into frame-local declarations.

// CHECK: io scale dir=1 owner=1 expr=vpiIntVar ts=vpiIntTypespec elem=null lr=null rr=null
// CHECK-NEXT: io x dir=1 owner=1 expr=null ts=vpiArrayTypespec elem=vpiIntTypespec lr=null rr=null
// CHECK-NEXT: io p dir=1 owner=1 expr=null ts=vpiBitTypespec elem=vpiBitTypespec lr=null rr=null
// CHECK-NEXT: io arr dir=3 owner=1 expr=null ts=vpiArrayTypespec elem=vpiLogicTypespec lr=0 rr=2
// CHECK-NEXT: io items dir=2 owner=1 expr=null ts=vpiArrayTypespec elem=vpiArrayTypespec lr=null rr=null
// CHECK-NEXT: seen=0 sum=126 arr=6,7,8 item=77

//--- top.sv
module top;
  typedef struct {
    int id;
    int val;
  } item_t;

  bit clk, t;
  int b[2];
  int seen = -1;
  bit [7:0] pv = 8'h15;
  logic [3:0] lv[0:2] = '{4'h1, 4'h2, 4'h3};
  item_t items[0:1][0:1];

  import "DPI-C" function int consume(
      input int scale,
      input int x[],
      input bit [] p,
      inout logic [] arr[0:2],
      output item_t items[][]);
  import "DPI-C" context function void probe_io();

  function automatic void recurse(int n);
    if (n)
      recurse(n - 1);
    else
      seen = consume(1, b, pv, lv, items);
  endfunction

  always #5 clk = !clk;
  always @(posedge clk) b[0] <= 1;
  always @(posedge clk) t = !t;
  always @(t) recurse(2);

  initial #9 begin
    int s;
    automatic int c[1:3] = '{10, 20, 30};
    probe_io();
    s = consume(2, c, pv, lv, items);
    $display("seen=%0d sum=%0d arr=%0d,%0d,%0d item=%0d",
             seen, s, lv[0], lv[1], lv[2], items[1][0].val);
    $finish(0);
  end
endmodule

//--- dpi.c
#include <svdpi.h>
#include <sv_vpi_user.h>
#include <stdio.h>

typedef struct {
  int id;
  int val;
} item_t;

int consume(int scale, const svOpenArrayHandle x, const svOpenArrayHandle p,
            svOpenArrayHandle arr, svOpenArrayHandle items) {
  int sum = 0;
  for (int i = svLow(x, 1); i <= svHigh(x, 1); ++i)
    sum += *(const int *)svGetArrElemPtr1(x, i);
  const svBitVecVal *pb = (const svBitVecVal *)svGetArrayPtr(p);
  int pval = (pb && scale > 1) ? (int)(*pb & 0xffu) : 0;
  if (scale > 1) {
    for (int i = svLow(arr, 1); i <= svHigh(arr, 1); ++i) {
      svLogicVecVal v = {0, 0};
      svGetLogicArrElemVecVal(&v, arr, i);
      v.aval = (v.aval + 5) & 0xfu;
      v.bval = 0;
      svPutLogicArrElemVecVal(arr, &v, i);
    }
    item_t *it = (item_t *)svGetArrElemPtr2(items, 1, 0);
    it->id = 1;
    it->val = 77;
  }
  return sum * scale + (pval ? 6 : 0);
}

static void print_bound(const char *label, vpiHandle h) {
  if (!h) {
    printf(" %s=null", label);
    return;
  }
  s_vpi_value v = {.format = vpiIntVal};
  vpi_get_value(h, &v);
  printf(" %s=%d", label, v.value.integer);
}

void probe_io(void) {
  vpiHandle fn = vpi_handle_by_name("top.consume", 0);
  vpiHandle it = vpi_iterate(vpiIODecl, fn);
  for (vpiHandle io; it && (io = vpi_scan(it));) {
    vpiHandle owner = vpi_handle(vpiTaskFunc, io);
    vpiHandle expr = vpi_handle(vpiExpr, io);
    vpiHandle ts = vpi_handle(vpiTypespec, io);
    vpiHandle elem = ts ? vpi_handle(vpiElemTypespec, ts) : 0;
    printf("io %s", vpi_get_str(vpiName, io));
    printf(" dir=%d owner=%d", vpi_get(vpiDirection, io),
           owner && vpi_compare_objects(owner, fn));
    printf(" expr=%s", expr ? vpi_get_str(vpiType, expr) : "null");
    printf(" ts=%s", ts ? vpi_get_str(vpiType, ts) : "null");
    printf(" elem=%s", elem ? vpi_get_str(vpiType, elem) : "null");
    print_bound("lr", vpi_handle(vpiLeftRange, io));
    print_bound("rr", vpi_handle(vpiRightRange, io));
    printf("\n");
  }
}
