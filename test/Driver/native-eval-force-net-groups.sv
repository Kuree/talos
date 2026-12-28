// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s

// A variable keeps its forced value until the next procedural write after
// release (IEEE 1800-2023 10.6.2). The helper reads that guarded variable.
// The continuous assignments drive ordinary wires (4.9.1).
module native_eval_force_net_groups;
  bit clk;
  bit [7:0] cnt, r, v, held;

  function automatic bit [7:0] read_v();
    return v;
  endfunction

  wire [7:0] w = cnt;
  wire [7:0] copy = v;
  wire [7:0] next_w = w + 1;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    cnt <= cnt + 1;
    r <= next_w;
    held <= read_v();
  end
  initial begin
    #13 force v = 50;
    #30 release v;
    #7 $display("held=%0d copy=%0d", held, copy);
    v = 7;
    #30 $finish;
  end
  final $display("final cnt=%0d r=%0d held=%0d", cnt, r, held);
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN-COUNT-2: reason=runtime-state-access operation=simulation.ref.load
// PLAN: talos eval executor inventory: tier1=1 tier2=0 runtime_checkpoints=2
// PLAN-NOT: compiling again with the generic scheduler
// CHECK: held=50 copy=50
// CHECK-NEXT: final cnt=8 r=8 held=7
