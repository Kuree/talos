// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  process short_wait, long_wait;
  initial begin
    short_wait = process::self();
    #4 $display("expired %0d", $time);
  end
  initial begin
    long_wait = process::self();
    #12 $display("future %0d", $time);
  end
  initial begin
    #1 short_wait.suspend();
    long_wait.suspend();
    #4 $strobe("first %0d", $time);
    #2 short_wait.resume();
    $strobe("second %0d", $time);
    #2 long_wait.resume();
    #4 $display("last %0d", $time);
  end
endmodule

// CHECK: first 5
// CHECK-NEXT: expired 7
// CHECK-NEXT: second 7
// CHECK-NEXT: future 12
// CHECK-NEXT: last 13
