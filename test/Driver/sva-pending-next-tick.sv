// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.12.9, F.3.4.3.3: R |=> P is (R ##1 1) |-> P. When the run ends
// with the tick of the match, there is no next tick and so no obligation: the
// implication holds, however strong P is, and its dual R #=# P does not, however
// weak P is. The attempts at 5, 15, 25 and 35 all match.
// CHECK-DAG: {{^}}weak_f 3 1{{$}}
// CHECK-DAG: {{^}}range_f 2 2{{$}}
// CHECK-DAG: {{^}}seq_f 3 1{{$}}
// CHECK-DAG: {{^}}goto_f 3 1{{$}}
// CHECK-DAG: {{^}}window_f 3 1{{$}}
// CHECK-DAG: {{^}}always_f 3 1{{$}}
// CHECK-DAG: {{^}}until_f 3 1{{$}}
// CHECK-DAG: {{^}}neg_f 1 3{{$}}
// CHECK-DAG: {{^}}strong_i 4 0{{$}}
// CHECK-DAG: {{^}}range_i 4 0{{$}}
// CHECK-DAG: {{^}}seq_i 3 1{{$}}
// CHECK-DAG: {{^}}goto_i 3 1{{$}}
// CHECK-DAG: {{^}}window_i 1 3{{$}}
// CHECK-DAG: {{^}}ev_i 1 3{{$}}
// CHECK-DAG: {{^}}until_i 1 3{{$}}
// CHECK-DAG: {{^}}neg_i 0 4{{$}}
module top;
  bit clk, a = 1, b = 1, c = 1;
  default clocking @(posedge clk); endclocking

  int weak_f_p, weak_f_f;
  weak_f: assert property (b #=# a) weak_f_p++; else weak_f_f++;
  final $display("weak_f %0d %0d", weak_f_p, weak_f_f);
  int range_f_p, range_f_f;
  range_f: assert property (b ##[1:2] c #=# a) range_f_p++; else range_f_f++;
  final $display("range_f %0d %0d", range_f_p, range_f_f);
  int seq_f_p, seq_f_f;
  seq_f: assert property (b #=# (a ##[1:2] a)) seq_f_p++; else seq_f_f++;
  final $display("seq_f %0d %0d", seq_f_p, seq_f_f);
  int goto_f_p, goto_f_f;
  goto_f: assert property (b #=# (a[->2])) goto_f_p++; else goto_f_f++;
  final $display("goto_f %0d %0d", goto_f_p, goto_f_f);
  int window_f_p, window_f_f;
  window_f: assert property (b #=# (a ##[1:$] !a)) window_f_p++; else window_f_f++;
  final $display("window_f %0d %0d", window_f_p, window_f_f);
  int always_f_p, always_f_f;
  always_f: assert property (b #=# always a) always_f_p++; else always_f_f++;
  final $display("always_f %0d %0d", always_f_p, always_f_f);
  int until_f_p, until_f_f;
  until_f: assert property (b #=# (a until !a)) until_f_p++; else until_f_f++;
  final $display("until_f %0d %0d", until_f_p, until_f_f);
  int neg_f_p, neg_f_f;
  neg_f: assert property (not (b #=# a)) neg_f_p++; else neg_f_f++;
  final $display("neg_f %0d %0d", neg_f_p, neg_f_f);
  int strong_i_p, strong_i_f;
  strong_i: assert property (b |=> strong(a)) strong_i_p++; else strong_i_f++;
  final $display("strong_i %0d %0d", strong_i_p, strong_i_f);
  int range_i_p, range_i_f;
  range_i: assert property (b ##[1:2] c |=> strong(a)) range_i_p++; else range_i_f++;
  final $display("range_i %0d %0d", range_i_p, range_i_f);
  int seq_i_p, seq_i_f;
  seq_i: assert property (b |=> strong(a ##[1:2] a)) seq_i_p++; else seq_i_f++;
  final $display("seq_i %0d %0d", seq_i_p, seq_i_f);
  int goto_i_p, goto_i_f;
  goto_i: assert property (b |=> strong(a[->2])) goto_i_p++; else goto_i_f++;
  final $display("goto_i %0d %0d", goto_i_p, goto_i_f);
  int window_i_p, window_i_f;
  window_i: assert property (b |=> strong(a ##[1:$] !a)) window_i_p++; else window_i_f++;
  final $display("window_i %0d %0d", window_i_p, window_i_f);
  int ev_i_p, ev_i_f;
  ev_i: assert property (b |=> s_eventually !a) ev_i_p++; else ev_i_f++;
  final $display("ev_i %0d %0d", ev_i_p, ev_i_f);
  int until_i_p, until_i_f;
  until_i: assert property (b |=> (a s_until !a)) until_i_p++; else until_i_f++;
  final $display("until_i %0d %0d", until_i_p, until_i_f);
  int neg_i_p, neg_i_f;
  neg_i: assert property (not (b |=> strong(a))) neg_i_p++; else neg_i_f++;
  final $display("neg_i %0d %0d", neg_i_p, neg_i_f);

  initial begin
    repeat (4) begin
      #5 clk = 1;
      #5 clk = 0;
    end
    $finish(0);
  end
endmodule
