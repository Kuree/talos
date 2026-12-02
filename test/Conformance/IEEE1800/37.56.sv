// CLAUSE: Multiclock sequence expression: a multiclock sequence iterates its clocked sequences, each with its own clocking event and sequence
// SINCE: 0.3.0
// RUN: %clang -c -fPIC %S/Inputs/37.56/probe.c -I%resource_dir/include -o %t.helper0.o
// RUN: %talos --std=1800-2023 --compile-threads=1 --top=top --vpi=full -O3 --execution-tier=%tier %s %t.helper0.o -o %t.exe
// RUN: %t.exe
// CHECK: top.ma expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=b
// CHECK-NEXT: clocked count=2
// CHECK: top.merge expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a ##1 b
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=e
// CHECK-NEXT: clocked count=2
// CHECK: top.paren expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=b
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=e
// CHECK-NEXT: clocked count=3
// CHECK: top.inherited expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=b
// CHECK-NEXT: clocked count=2
// CHECK: top.same expr=vpiOperation
// CHECK-NEXT: clocked count=0
// CHECK: top.declared expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a ##[2:3] b
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=e
// CHECK-NEXT: clocked count=2
// CHECK: top.named_call expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=call leaf_at_c2
// CHECK-NEXT: clocked count=2
// CHECK: top.match_decl expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=first_match
// CHECK-NEXT: clocked count=2
// CHECK: top.intersect_decl expr=vpiMulticlockSequenceExpr
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c1 seq=a
// CHECK-NEXT: clocked=vpiClockedSeq event=posedge {{\\?}}c2 seq=intersect
// CHECK-NEXT: clocked count=2

module top;
  logic c1 = 0, c2 = 0, a = 1, b = 1, e = 1;
  default clocking cb @(posedge c1); endclocking
  ma: assert property (@(posedge c1) a ##1 @(posedge c2) b);
  merge: assert property (@(posedge c1) (a ##1 @(posedge c1) b)
                         ##0 @(posedge c2) e);
  paren: assert property (@(posedge c1) a ##1 (@(posedge c2) b) ##1 e);
  inherited: assert property (a ##1 @(posedge c2) b);
  same: assert property (@(posedge c1) a ##1 @(posedge c1) b);
  sequence declared;
    @(posedge c1) (a ##[2:3] b) ##0 @(posedge c2) e;
  endsequence
  sequence leaf_at_c2; @(posedge c2) b; endsequence
  named_call: assert property (@(posedge c1) a ##1 leaf_at_c2);
  sequence match_decl;
    @(posedge c1) a ##1 first_match(@(posedge c2) b);
  endsequence
  sequence intersect_decl;
    @(posedge c1) a ##1 ((@(posedge c2) b) intersect (@(posedge c2) e));
  endsequence
  import "DPI-C" context function void probe();
  initial begin probe(); $finish; end
endmodule
