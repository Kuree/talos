// RUN: %target_plugin_cxx -std=c++17 %target_pic -fno-exceptions -fno-rtti \
// RUN:   -c %S/Inputs/vpi-object-model-walker.cpp -I%resource_dir/include \
// RUN:   -I%source_root/include -I%obj_root/include -o %t.walker.o
// RUN: talos --std=1800-2023 --top=top --vpi=full -O0 %s %t.walker.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

// One of the vpi-object-model-*.sv designs. The shared walker asks every
// property and relation the generated LRM model makes legal, on every object
// it reaches, and prints per kind how many legal queries answered on at least
// one object and how many (object, query) pairs answered. A legal query may
// rightly be empty in this design (an unnamed block has no name), so the lines
// below are an exact record of today's answers, including the known-wrong ones
// listed under "Today". Any changed line needs an explanation: a fixed gap or a
// regression. The executable's standard error lists every legal (kind, query)
// with its answer count and first VPI error; diff it before and after a change
// to see which query moved.

// Today: some selects and operations inside expressions are unreachable,
// and one assignment has empty lhs/rhs relations.

// IEEE 1800-2023 37.17-37.26, 37.28, 37.58-37.59: variables of every kind,
// typespecs, aggregates, fixed and dynamic arrays, queues, associative arrays,
// selects, and parameters.
module child;
  parameter int Q = 1;
endmodule

module top;
  typedef enum logic [1:0] {A, B, C} color_t;
  typedef color_t color_alias_t;
  typedef struct packed { logic [1:0] hi; logic [3:0] lo; } packed_t;
  typedef struct { int a; byte b; } unpacked_t;
  typedef union packed { logic [7:0] w; logic [7:0] u; } packed_union_t;
  typedef union tagged { int i; real r; } tagged_t;
  typedef int row_t [2:0];
  typedef time my_time_t;
  parameter int P = 4'b1010;
  localparam real R = 2.5;
  parameter type T = logic [3:0];
  int i = -3;
  shortint si = 300;
  longint li = 1;
  byte by = 8'h7f;
  integer ig = 5;
  bit [2:0] bv = 3'd5;
  logic [7:0] lv = 8'hA5;
  reg r1 = 1;
  real rv = 2.5;
  shortreal sr = 1.0;
  time tv = 10;
  realtime rt = 1.5;
  string s = "ab";
  chandle ch;
  color_t c = B;
  color_alias_t ca = C;
  packed_t p = '{1, 11};
  unpacked_t up = '{1, 2};
  packed_union_t un = 8'h42;
  tagged_t ta = tagged i 4;
  row_t rw;
  my_time_t mt;
  T typed;
  logic [7:0] mem [3:0];
  logic [1:0][3:0] pa;
  int dyn [];
  int q [$];
  int aa [string];
  logic [7:0] sel;
  child sub();
  defparam sub.Q = 12;
  specify
    specparam sp = 3;
  endspecify
  initial begin
    dyn = new[2];
    q.push_back(1);
    aa["k"] = 2;
    mem[1] = 8'h5;
    sel = lv[3:0] + lv[2] + lv[1 +: 2] + mem[1][2] + pa[1] + p.lo;
  end
  import "DPI-C" context function void vpi_object_model_audit();
  initial #1 vpi_object_model_audit();
endmodule

// CHECK: null objects=1 properties=3/5 relations=3/12 answers=6
// CHECK-NEXT: vpiAssignment objects=4 properties=7/8 relations=3/8 answers=37
// CHECK-NEXT: vpiBegin objects=1 properties=5/7 relations=3/21 answers=8
// CHECK-NEXT: vpiConstant objects=157 properties=8/10 relations=3/5 answers=1132
// CHECK-NEXT: vpiDefParam objects=1 properties=5/5 relations=3/3 answers=8
// CHECK-NEXT: vpiDelayControl objects=1 properties=5/6 relations=3/5 answers=8
// CHECK-NEXT: vpiFuncCall objects=1 properties=6/11 relations=2/8 answers=8
// CHECK-NEXT: vpiFunction objects=1 properties=17/19 relations=3/27 answers=20
// CHECK-NEXT: vpiInitial objects=2 properties=5/5 relations=4/5 answers=18
// CHECK-NEXT: vpiIntegerVar objects=1 properties=21/24 relations=5/19 answers=26
// CHECK-NEXT: vpiModule objects=2 properties=23/27 relations=15/52 answers=62
// CHECK-NEXT: vpiOperation objects=1 properties=7/11 relations=4/7 answers=11
// CHECK-NEXT: vpiParameter objects=3 properties=15/15 relations=5/12 answers=60
// CHECK-NEXT: vpiRealVar objects=3 properties=21/24 relations=6/19 answers=78
// CHECK-NEXT: vpiReg objects=15 properties=21/24 relations=13/24 answers=454
// CHECK-NEXT: vpiRegBit objects=85 properties=21/24 relations=8/20 answers=2420
// CHECK-NEXT: vpiSpecParam objects=1 properties=13/13 relations=1/6 answers=14
// CHECK-NEXT: vpiTimeVar objects=2 properties=21/24 relations=5/19 answers=51
// CHECK-NEXT: vpiTimeQueue objects=1 properties=3/3 relations=0/1 answers=3
// CHECK-NEXT: vpiVarSelect objects=1 properties=10/13 relations=4/8 answers=14
// CHECK-NEXT: vpiRange objects=30 properties=6/6 relations=2/2 answers=222
// CHECK-NEXT: vpiRegArray objects=5 properties=23/26 relations=10/25 answers=154
// CHECK-NEXT: vpiPackage objects=1 properties=19/23 relations=0/28 answers=19
// CHECK-NEXT: vpiTypeParameter objects=1 properties=8/8 relations=5/6 answers=13
// CHECK-NEXT: vpiLongIntVar objects=1 properties=21/24 relations=5/19 answers=26
// CHECK-NEXT: vpiShortIntVar objects=1 properties=21/24 relations=5/19 answers=26
// CHECK-NEXT: vpiIntVar objects=6 properties=21/24 relations=7/19 answers=159
// CHECK-NEXT: vpiShortRealVar objects=1 properties=21/24 relations=4/19 answers=25
// CHECK-NEXT: vpiByteVar objects=2 properties=21/24 relations=6/19 answers=52
// CHECK-NEXT: vpiStringVar objects=1 properties=21/24 relations=4/19 answers=25
// CHECK-NEXT: vpiEnumVar objects=2 properties=23/26 relations=6/23 answers=58
// CHECK-NEXT: vpiStructVar objects=2 properties=24/27 relations=7/25 answers=62
// CHECK-NEXT: vpiUnionVar objects=2 properties=24/27 relations=7/25 answers=62
// CHECK-NEXT: vpiBitVar objects=1 properties=21/24 relations=9/23 answers=30
// CHECK-NEXT: vpiChandleVar objects=1 properties=21/24 relations=4/19 answers=25
// CHECK-NEXT: vpiLongIntTypespec objects=1 properties=5/6 relations=1/2 answers=6
// CHECK-NEXT: vpiShortRealTypespec objects=1 properties=5/6 relations=1/2 answers=6
// CHECK-NEXT: vpiByteTypespec objects=3 properties=5/6 relations=1/2 answers=18
// CHECK-NEXT: vpiShortIntTypespec objects=1 properties=5/6 relations=1/2 answers=6
// CHECK-NEXT: vpiIntTypespec objects=24 properties=5/6 relations=1/2 answers=120
// CHECK-NEXT: vpiStringTypespec objects=2 properties=5/6 relations=1/2 answers=12
// CHECK-NEXT: vpiChandleTypespec objects=1 properties=5/6 relations=1/2 answers=6
// CHECK-NEXT: vpiEnumTypespec objects=2 properties=6/6 relations=4/4 answers=19
// CHECK-NEXT: vpiEnumConst objects=3 properties=6/6 relations=1/1 answers=21
// CHECK-NEXT: vpiIntegerTypespec objects=1 properties=5/6 relations=1/2 answers=6
// CHECK-NEXT: vpiTimeTypespec objects=3 properties=6/6 relations=2/2 answers=20
// CHECK-NEXT: vpiRealTypespec objects=8 properties=5/6 relations=1/2 answers=42
// CHECK-NEXT: vpiStructTypespec objects=2 properties=8/8 relations=2/3 answers=20
// CHECK-NEXT: vpiUnionTypespec objects=2 properties=8/8 relations=2/3 answers=20
// CHECK-NEXT: vpiBitTypespec objects=13 properties=6/7 relations=5/6 answers=95
// CHECK-NEXT: vpiLogicTypespec objects=38 properties=6/7 relations=5/6 answers=330
// CHECK-NEXT: vpiArrayTypespec objects=6 properties=7/7 relations=7/7 answers=63
// CHECK-NEXT: vpiTypespecMember objects=8 properties=7/7 relations=1/2 answers=64
// CHECK-NEXT: vpiMethodFuncCall objects=1 properties=6/11 relations=1/9 answers=7
// CHECK-NEXT: audit end
