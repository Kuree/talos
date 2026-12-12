// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic lo, a, b;
  wire hi;
  bit [1:0] src;
  int d = 5, calls;
  function automatic int ticks(input int delay_ticks);
    calls++;
    return delay_ticks;
  endfunction

  // The storage and driver descriptors can have the same numeric ID.
  assign #(ticks(d)) {hi, lo} = src;
  assign #5 {>>{a, b}} = src;
  initial begin
    deassign lo;
    #6 $display("first %b%b %b%b calls=%0d", hi, lo, a, b, calls);
    #1 src = 2'b10;
    #2 src = 2'b11; // The unchanged high bit must wait until time 14 too.
    #1 d = 1;
    #3 $display("pending %b%b %b%b calls=%0d", hi, lo, a, b, calls);
    #2 $display("last %b%b %b%b calls=%0d", hi, lo, a, b, calls);
  end
endmodule

// CHECK: first 00 00 calls=1
// CHECK-NEXT: pending 00 00 calls=3
// CHECK-NEXT: last 11 11 calls=3
