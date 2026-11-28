// RUN: talos -O3 --vpi=off --native-scheduler=eval --mlir-timing %s -o %t.eval 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.eval > %t.out && FileCheck %s < %t.out
// RUN: talos -O3 --vpi=off --native-scheduler=eval --active-handoffs=runtime %s -o %t.runtime
// RUN: %t.runtime | diff -u %t.out -

// A and B form a process-level cycle without a bit-level one: A reads dirty
// before it writes evict, and B reads evict and writes dirty. Active re-arm
// interleaving runs A whole, hands off to B, and rechecks A's inputs (IEEE
// 1800-2023 4.7). The generated evaluator must run the handoff exactly as the
// runtime's ranked selection does: B between A's two bodies, A's wakes
// discarded while it is suspended (9.4.2). The monitor counts every value
// change, glitches included, so any other evaluation order changes its sum.
// Unrelated owners spread the ready set over several words.
module top;
  logic [3:0] q, d_a, d_b;
  logic evict, dirty, x, y;
  int changes, sum;
  logic [95:0] fan;
  for (genvar i = 0; i < 96; i++) begin : g
    always_comb fan[i] = q[i % 4] ^ d_b[i % 3];
  end
  always_comb begin
    d_a = q;
    if (dirty) d_a = d_a + 4'd1;
    evict = 1'b0;
    if (x) evict = 1'b1;
  end
  always_comb begin
    d_b = q;
    if (evict) d_b = 4'd0;
    dirty = 1'b0;
    if (y | evict) dirty = 1'b1;
  end
  always @(d_a or d_b or evict or dirty) begin
    changes = changes + 1;
    sum = sum * 31 + {d_a, d_b, evict, dirty, ^fan};
  end
  initial begin
    q = 0; x = 0; y = 0; changes = 0; sum = 0;
    repeat (3000) begin
      #1;
      case ($urandom % 4)
        0: x = $urandom % 2;
        1: y = $urandom % 2;
        2: q = $urandom % 16;
        3: begin x = $urandom % 2; q = $urandom % 16; end
      endcase
    end
    #1 $display("changes=%0d sum=%0d", changes, sum);
    $finish;
  end
endmodule

// PLAN: talos eval handoff bodies: actor={{.*}} continuations=1
// PLAN: talos eval handoff selection: actor={{[0-9]+}} owners={{[0-9]+}},{{[0-9]+}},{{[0-9]+}}{{$}}
// CHECK: changes=2177 sum=415412746
