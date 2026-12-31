// RUN: talos -O3 %s -o %t.exe && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe 2>&1 | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2: an integer-only NBA to a member of a struct
// that also contains an unwritten real sibling retains static NBA
// specialization and stays in the compiled periodic clock loop.
module top;
  typedef struct {
    int tag;
    real sample;
  } packet;

  bit clk;
  packet q;
  always #4 clk = ~clk;
  always @(posedge clk) q.tag <= q.tag + 1;

  initial begin
    #801 $display("tag=%0d", q.tag);
    $finish(0);
  end
endmodule

// CHECK: tag=100
// CHECK: nba_queue_enqueues=0
// CHECK: periodic_preparations=1
// CHECK: periodic_slot_drains=0
