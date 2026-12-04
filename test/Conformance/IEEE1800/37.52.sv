// CLAUSE: Property specification: a property spec gives its clocking event, disable condition and property expression, whose operator, operands and strength are readable
// SINCE: 0.3.0
// RUN: %clang -c -fPIC %S/Inputs/37.52/probe.c -I%resource_dir/include -o %t.helper0.o
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --vpi=full -O3 --execution-tier=%tier %s %t.helper0.o -o %t.exe
// RUN: %t.exe
// CHECK: pa spec=vpiPropertySpec event=posedge {{\\?}}clk disable=rst expr=vpiOperation
// CHECK-NEXT: overlap_imply=1 nexttime=0
// CHECK-NEXT: operand a
// CHECK-NEXT: operand b
// CHECK-NEXT: operands=2
// CHECK: pn spec=vpiPropertySpec event=negedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=1 strong=1
// CHECK-NEXT: operand a
// CHECK-NEXT: operands=1
// CHECK: pw spec=vpiPropertySpec event=negedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=1 strong=0
// CHECK: p0 spec=vpiPropertySpec event=negedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=1 strong=0
// CHECK-NEXT: operand a
// CHECK-NEXT: operand 0
// CHECK-NEXT: operands=2
// CHECK: pe spec=vpiPropertySpec event=posedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=0 strong=1
// CHECK-NEXT: operand a
// CHECK-NEXT: operand 2
// CHECK-NEXT: operand $
// CHECK-NEXT: operands=3
// CHECK: pb spec=vpiPropertySpec event=posedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=0 strong=0
// CHECK-NEXT: operand a
// CHECK-NEXT: operand 1
// CHECK-NEXT: operand 1
// CHECK-NEXT: operands=3
// CHECK: pu spec=vpiPropertySpec event=posedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=0 strong=0
// CHECK-NEXT: operand a
// CHECK-NEXT: operands=1
// CHECK: pv spec=vpiPropertySpec event=posedge {{\\?}}clk disable=null expr=vpiOperation
// CHECK-NEXT: overlap_imply=0 nexttime=0 strong=1
// CHECK-NEXT: operand a
// CHECK-NEXT: operands=1

// CHECK: sequence cycle=1 strong=1 nested_cycle=1 inner_delay=1 outer_delay=2
// CHECK-NEXT: sequence operands=1,1,1
// CHECK: case kind=vpiCaseProperty condition=key
// CHECK-NEXT: case item=vpiCasePropertyItem labels 0 1 body=vpiClockedProp
// CHECK-NEXT: nested event=posedge {{\\?}}clk body=a
// CHECK-NEXT: case item=vpiCasePropertyItem labels 2 body=vpiReg
// CHECK-NEXT: case item=vpiCasePropertyItem labels-null body=vpiReg
// CHECK: sequence formal and actual use property clock=0,0

// Detail 2: a nexttime's constant operand is given only when it differs from 1. Detail 3: s_nexttime is the strong form.
module top;
  logic clk = 0, rst = 0, a = 1, b = 1;
  logic [1:0] key = 0;
  pa: assert property (@(posedge clk) disable iff (rst) a |-> b);
  pn: assert property (@(negedge clk) s_nexttime[1] a);
  pw: assert property (@(negedge clk) nexttime a);
  p0: assert property (@(negedge clk) nexttime[0] a);
  pe: assert property (@(posedge clk) s_eventually[2:$] a);
  pb: assert property (@(posedge clk) always[1:1] a);
  // Detail 2 gives no rule for always and s_eventually written without a
  // range; our reading is that they have only their property operand.
  pu: assert property (@(posedge clk) always a);
  pv: assert property (@(posedge clk) s_eventually a);
  ps: assert property (@(posedge clk) strong(a ##1 b ##2 a));
  // Details 4 and 5: group the labels of an arm, and expose no default labels.
  pc: assert property (@(posedge clk) case (key)
    0, 1: @(posedge clk) a;
    2: b;
    default: a;
  endcase);
  property pseq(sequence q = @(negedge clk) a);
    @(posedge clk) a;
  endproperty
  pcall: assert property (pseq());
  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule
