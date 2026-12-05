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
// below record the current answers and reflect the limitations described below.
// The executable's standard error lists each legal (kind, query) with its
// answer count and first VPI error, which helps explain changes to these lines.

// Let declarations expose their formal ports and lexical body. The five concurrent
// directives still contribute five synthetic vpiAlways and five named-block
// occurrences. Immediate labels and timing flags are carried by their assertion
// statements. A bare assertion terminator has no pass action handle. All
// assertion directives return their enclosing instance. Static directives
// expose their source actions, resolved clocks, assertion flags, and property
// specifications or instances. The declaration of p exposes its written
// clock, implication, and cycle delay. Sequence declarations expose formals and
// written local variables. Sequence instances expose declarations and arguments.
// Multiclock sequences expose each clock and its local sequence body.

// IEEE 1800-2023 37.48-37.57: clocking blocks, immediate and concurrent
// assertions, property and sequence declarations, multiclock sequences, let.
// Talos currently runs multiclock handoff only for a directive without
// disable iff, so this one lives outside top's default disable iff.
module multiclock(input logic clk, clk2, a, b);
  multi: assert property (@(posedge clk) a ##1 @(posedge clk2) b);
endmodule

module top;
  logic clk = 0, clk2 = 0, a = 1, b = 1, rst = 0;
  // Clocks change only at even times, so the odd-time audit has its own slot.
  always #2 clk = ~clk;
  always #4 clk2 = ~clk2;

  default clocking cb @(posedge clk);
    default input #1 output #2;
    input a;
    output b;
  endclocking

  default disable iff (rst);

  let both(x, y) = x && y;

  sequence s(x, y);
    int v;
    (x, v = 1) ##1 (y && v == 1);
  endsequence

  property p(x, y);
    @(posedge clk) x |-> ##1 y;
  endproperty

  checked_p: assert property (p(a, b)) else $error("failed");
  inferred: assert property (a |=> b);
  assumed: assume property (@(cb iff a) a) else ;
  covered_s: cover sequence (@(posedge clk) s(a, b)) begin : on_cover
  end
  multiclock mc(.clk(clk), .clk2(clk2), .a(a), .b(b));

  import "DPI-C" context function void vpi_object_model_audit();
  initial begin
    simple: assert (both(a, b));
    deferred: assume #0 (a);
    final_c: cover final (b);
    #9 vpi_object_model_audit();
    $finish;
  end
endmodule

// CHECK: null objects=1 properties=3/5 relations=4/12 answers=7
// CHECK-NEXT: vpiAlways objects=7 properties=6/6 relations=4/5 answers=70
// CHECK-NEXT: vpiAssignment objects=2 properties=7/8 relations=3/8 answers=20
// CHECK-NEXT: vpiBegin objects=1 properties=5/7 relations=3/21 answers=8
// CHECK-NEXT: vpiConstant objects=33 properties=8/10 relations=3/5 answers=270
// CHECK-NEXT: vpiDelayControl objects=6 properties=5/6 relations=3/5 answers=42
// CHECK-NEXT: vpiEventControl objects=1 properties=5/6 relations=1/5 answers=6
// CHECK-NEXT: vpiFuncCall objects=1 properties=6/11 relations=2/8 answers=8
// CHECK-NEXT: vpiFunction objects=1 properties=17/19 relations=3/27 answers=20
// CHECK-NEXT: vpiInitial objects=1 properties=5/5 relations=4/5 answers=9
// CHECK-NEXT: vpiIODecl objects=4 properties=11/11 relations=4/10 answers=60
// CHECK-NEXT: vpiModule objects=2 properties=23/27 relations=18/52 answers=68
// CHECK-NEXT: vpiNamedBegin objects=6 properties=7/7 relations=3/21 answers=54
// CHECK-NEXT: vpiNet objects=4 properties=25/28 relations=6/24 answers=124
// CHECK-NEXT: vpiNullStmt objects=1 properties=5/6 relations=1/3 answers=6
// CHECK-NEXT: vpiOperation objects=21 properties=7/11 relations=4/7 answers=174
// CHECK-NEXT: vpiPort objects=4 properties=14/14 relations=5/7 answers=76
// CHECK-NEXT: vpiReg objects=6 properties=21/24 relations=9/24 answers=174
// CHECK-NEXT: vpiSysTaskCall objects=2 properties=8/9 relations=1/6 answers=18
// CHECK-NEXT: vpiTimeQueue objects=3 properties=3/3 relations=0/1 answers=9
// CHECK-NEXT: vpiPackage objects=1 properties=19/23 relations=0/28 answers=19
// CHECK-NEXT: vpiIntVar objects=1 properties=20/24 relations=1/19 answers=21
// CHECK-NEXT: vpiIntTypespec objects=13 properties=5/6 relations=1/2 answers=54
// CHECK-NEXT: vpiBitTypespec objects=1 properties=4/7 relations=1/6 answers=5
// CHECK-NEXT: vpiLogicTypespec objects=20 properties=6/7 relations=1/6 answers=134
// CHECK-NEXT: vpiClockingBlock objects=1 properties=9/9 relations=7/26 answers=16
// CHECK-NEXT: vpiClockingIODecl objects=2 properties=9/9 relations=3/3 answers=22
// CHECK-NEXT: vpiPropertyDecl objects=1 properties=7/7 relations=3/5 answers=10
// CHECK-NEXT: vpiPropertySpec objects=5 properties=5/5 relations=3/3 answers=37
// CHECK-NEXT: vpiMulticlockSequenceExpr objects=1 properties=3/6 relations=1/2 answers=4
// CHECK-NEXT: vpiClockedSeq objects=2 properties=3/5 relations=2/2 answers=10
// CHECK-NEXT: vpiPropertyInst objects=1 properties=9/10 relations=4/6 answers=13
// CHECK-NEXT: vpiSequenceDecl objects=1 properties=7/7 relations=3/5 answers=10
// CHECK-NEXT: vpiSequenceInst objects=1 properties=3/11 relations=3/6 answers=6
// CHECK-NEXT: vpiImmediateAssert objects=1 properties=12/12 relations=3/8 answers=15
// CHECK-NEXT: vpiSeqFormalDecl objects=4 properties=7/7 relations=0/2 answers=28
// CHECK-NEXT: vpiAssert objects=3 properties=12/12 relations=5/8 answers=49
// CHECK-NEXT: vpiAssume objects=1 properties=12/12 relations=5/8 answers=17
// CHECK-NEXT: vpiCover objects=1 properties=13/13 relations=5/7 answers=18
// CHECK-NEXT: vpiImmediateAssume objects=1 properties=12/12 relations=3/8 answers=15
// CHECK-NEXT: vpiImmediateCover objects=1 properties=12/12 relations=3/7 answers=15
// CHECK-NEXT: vpiPropFormalDecl objects=2 properties=7/7 relations=0/2 answers=14
// CHECK-NEXT: vpiLetDecl objects=1 properties=6/6 relations=3/3 answers=9
// CHECK-NEXT: audit end
