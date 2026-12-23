// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.7: a process that is suspended while it waits is
// desensitized to what it waits for. A wait_order sees no event that is
// triggered until the process is resumed, and then goes on from the events it
// had seen before.
module top;
  process unseen, partial;
  event a, b, c, d;
  initial begin
    unseen = process::self();
    wait_order (a, b) $display("%0t unseen in order", $time);
    else $display("%0t unseen out of order", $time);
  end
  initial begin
    partial = process::self();
    wait_order (c, d) $display("%0t partial in order", $time);
    else $display("%0t partial out of order", $time);
  end
  initial begin
    #1 ->c;
    #1 unseen.suspend();
    partial.suspend();
    #1 ->a;
    ->d;
    #1 ->b;
    #1 unseen.resume();
    partial.resume();
    #1 $display("%0t %s %s", $time, unseen.status().name(),
                partial.status().name());
    ->b;
    ->d;
    #1 $finish(0);
  end
endmodule

// CHECK: 6 WAITING WAITING
// CHECK-DAG: 6 unseen out of order
// CHECK-DAG: 6 partial in order
