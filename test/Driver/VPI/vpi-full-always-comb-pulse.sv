// RUN: talos -O3 --two-state --vpi=full %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 4.7, 9.2.2.2, 9.4.2: each always_comb writes a default and
// then conditionally the value that the other one watches, so from t=5 each
// run pulses the other's input. With --vpi=full, as with --vpi=off, the two
// processes run in a terminating legal Active interleaving and settle in the
// time step of the change.
// CHECK: before t=5
// CHECK-NEXT: dirty_rd_en=1 evict=1 buffer_next=0 tx_next=1
// CHECK-NEXT: after t=10
module top;
  bit send_ready = 0;
  bit return_ready = 0;
  bit dirty_rd_en, evict;
  bit buffer_next, tx_next;

  always_comb begin : p_buffer
    dirty_rd_en = 0;
    buffer_next = !evict;
    if (send_ready) dirty_rd_en = 1;
  end

  always_comb begin : p_tx_stat
    evict = 0;
    tx_next = dirty_rd_en;
    if (return_ready) evict = 1;
  end

  initial begin
    #5;
    $display("before t=%0t", $time);
    send_ready = 1;
    return_ready = 1;
    #5;
    $display("dirty_rd_en=%b evict=%b buffer_next=%b tx_next=%b", dirty_rd_en,
             evict, buffer_next, tx_next);
    $display("after t=%0t", $time);
    $finish;
  end
endmodule
