// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic [3:0] q[0:3];
  assign #5 {>>{q with [1], q with [2:3]}} = 12'habc;
  initial begin
    #3 $display("early %h%h%h%h", q[0], q[1], q[2], q[3]);
    #3 $display("late %h%h%h%h", q[0], q[1], q[2], q[3]);
  end
endmodule
// CHECK: early xxxx
// CHECK-NEXT: late xabc
