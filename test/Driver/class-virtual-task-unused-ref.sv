// RUN: talos -O1 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 8.20, 13.5.2: a virtual task with a single implementation is
// called with a ref argument whose variable nothing uses after the call.

// CHECK: 1 done 2
// CHECK-NEXT: 2 done 3
// CHECK-NOT: {{.}}
module top;
  int log = 0;
  class Driver;
    virtual task drive(ref int value);
      #1 value++;
      log = value;
    endtask
  endclass

  task automatic run(Driver driver, int start);
    int value = start;
    if (start != 0) driver.drive(value);
    $display("%0t done %0d", $time, log);
  endtask

  initial begin
    automatic Driver driver = new;
    run(driver, 1);
    run(driver, 2);
    $finish(0);
  end
endmodule
