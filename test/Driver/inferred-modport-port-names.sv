// RUN: talos -emit-sim %s -o %t 2>&1 | FileCheck %s --implicit-check-not='warning:'

// A port of a modport expression has its own name (IEEE 1800-2023 25.5.4),
// which is what the source uses, whatever the expression is.
interface I;
  logic [3:0] a, d;
  int k;
  function automatic int next(int n); return n+1; endfunction
  modport M(input .joined({a, d}), .called(next(k)), .named(a), .part(a[2:1]));
endinterface
module top;
  I u();
  virtual I.M v=u, list[2];
  int i;
  longint z[5];
  always_comb z[0]=v.joined;
  always_comb z[1]=v.called;
  always_latch z[2]=v.named;
  always @* z[3]=list[i].part;
  always_comb if (0) z[4]=v.joined;
endmodule

// CHECK-DAG: :16:20): warning: always_comb does not react to changes of 'v.joined'
// CHECK-DAG: :17:20): warning: always_comb does not react to changes of 'v.called'
// CHECK-DAG: :18:21): warning: always_latch does not react to changes of 'v.named'
// CHECK-DAG: :19:18): warning: @* does not react to changes of 'list[i].part'
// CHECK-DAG: :20:27): warning: always_comb does not react to changes of 'v.joined'
