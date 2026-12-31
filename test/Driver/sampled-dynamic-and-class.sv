// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1: sampled values of aggregates with dynamic members
// (queues, dynamic arrays, associative arrays) and class handles snapshot
// their Preponed handles/container values, even under same-step mutations.
module top;
  class C;
    int id;
    function new(int v = 0); id = v; endfunction
  endclass
  typedef struct { int cnt; int q[$]; } SQ;
  typedef struct { int cnt; int d[]; } SD;
  typedef struct { int cnt; int m[int]; } SM;
  typedef struct { int x; C h; } SH;

  bit clk;
  SQ sq[2];
  SD sd[2];
  SM sm[2];
  SH holder;
  C ha[2];
  int i = 1;
  int step = 0;

  function automatic int firstCnt(SM value);
    return value.cnt;
  endfunction

  assert property (@(posedge clk) sq[0] == sq[1]) $display("SQ P"); else $display("SQ F");
  assert property (@(posedge clk) sd[0] == sd[1]) $display("SD P"); else $display("SD F");
  assert property (@(posedge clk) sm[0] == sm[1]) $display("SM P"); else $display("SM F");
  assert property (@(posedge clk) ha[i] == null) $display("HA P"); else $display("HA F");
  assert property (@(posedge clk) holder.h == null) $display("SH P"); else $display("SH F");

  always @(posedge clk) begin
    step++;
    if (step == 1) begin
      // Same-step writes in Active must not affect Observed assertions or $sampled.
      sq[0].q.push_back(99);
      sd[0].d = new[1]('{1});
      sm[0].m[5] = 42;
      ha[1] = new(7);
      holder.h = new(8);
    end else if (step == 2) begin
      sq[0].q.delete();
      sd[0].d.delete();
      sm[0].m.delete();
      ha[1] = null;
      holder.h = null;
    end
    #0 $display("FN %0d %0d", $sampled(firstCnt(sm[0])), $sampled(sq[0].q).size());
  end

  initial begin
    #1 sq[0].cnt = 7; sq[1].cnt = 7;
       sd[0].cnt = 7; sd[1].cnt = 7;
       sm[0].cnt = 7; sm[1].cnt = 7;
    #1 clk = 1;
    #1 clk = 0;
    #1 clk = 1;
    #1 clk = 0;
    #1 clk = 1;
    #1;
  end
endmodule

// CHECK: FN 7 0
// CHECK-DAG: SQ P
// CHECK-DAG: SD P
// CHECK-DAG: SM P
// CHECK-DAG: HA P
// CHECK-DAG: SH P
// CHECK: FN 7 1
// CHECK-DAG: SQ F
// CHECK-DAG: SD F
// CHECK-DAG: SM F
// CHECK-DAG: HA F
// CHECK-DAG: SH F
// CHECK: FN 7 0
// CHECK-DAG: SQ P
// CHECK-DAG: SD P
// CHECK-DAG: SM P
// CHECK-DAG: HA P
// CHECK-DAG: SH P
