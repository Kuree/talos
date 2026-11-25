// RUN: talos -O3 --two-state --vpi=off --mlir-verify-each --mlir-timing %s -o %t.exe 2> %t.plan && FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --two-state --vpi=off %s -o %t.ref && %t.ref | FileCheck %s

module native_idle_memory_checkpoint_loop;
  bit clk;
  bit [3:0] mask;
  int count[16], previous, ack, mem[int];
  always #5 clk = ~clk;
  for (genvar i = 0; i < 16; i++)
    always @(posedge clk) count[i] <= count[i] + i + 1;
  always @(posedge clk) begin
    fork previous <= count[15]; join_none
  end

  // Multiple banks can be active on the same edge. Each blocking store must
  // run, and the NBAs on that edge must all sample the same old ack.
  always @(posedge clk) begin
    for (int bank = 0; bank < 4; bank++) begin
      if (mask[bank] && (count[0][0] || bank == 1)) begin
        mem[4 * count[0] + bank] = count[15] + bank;
        ack <= ack + 1;
      end
    end
  end
  initial begin
    int checksum = 0;
    for (int i = 0; i < 64; i++) begin
      @(negedge clk);
      mask = (i % 7 == 0) ? 4'hf : (i % 9 == 1) ? 4'h2 : 4'h0;
    end
    @(negedge clk);
    foreach (mem[i]) checksum = checksum * 11 + i + mem[i];
    $display("ack=%0d entries=%0d checksum=%0d previous=%0d",
             ack, mem.num(), checksum, previous);
    $finish;
  end
endmodule

// PLAN: talos idle checkpoint guard:
// CHECK: ack=16 entries=31 checksum=-411369554 previous=1024
