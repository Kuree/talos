// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 21.2.3, 9.7: $monitoron displays at once, as part of the
// statement of the process that calls it, which is therefore RUNNING (1) if
// the $monitor reports its status. At the end of the time step it is WAITING
// (2), which is another value than the one displayed last.
module top;
  process p;
  int count;
  initial begin
    p = process::self();
    $monitor("%0t running=%b count=%0d", $time,
             p.status() == process::RUNNING, count);
    #5 $monitoroff;
    #5 count++;
    $monitoron;
    #5 count++;
    #5 $finish(0);
  end
endmodule

// CHECK: 0 running=0 count=0
// CHECK-NEXT: 10 running=1 count=1
// CHECK-NEXT: 10 running=0 count=1
// CHECK-NEXT: 15 running=0 count=2
// CHECK-NOT: running
