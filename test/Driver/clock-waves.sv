// RUN: %talos -O2 --vpi=off --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=LOOP
// RUN: %t | FileCheck %s
// RUN: %talos -O2 --vpi=off --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: %talos -O2 --vpi=off --execution-tier=bytecode %s -o %t.bytecode && %t.bytecode | FileCheck %s
// RUN: %talos -O2 --vpi=read %s -o %t.read && %t.read | FileCheck %s

// A process that only alternates one signal at times known at compile time is
// a clock, whatever its statements look like (IEEE 1800-2023 9.4.1, 9.4.5).
// Each line has the number of changes up to time 199 and the sum of their
// times. A force of another signal (10.6.2) changes nothing.
// LOOP-NOT: is a clock
module clock_waves #(parameter HALF = 8);
  logic a = 0, b = 0, c = 0, d = 0, e = 0, reset, forced = 0;
  logic f = 1, g = 0;
  int count[7], total[7];

  // 5, 10, 15, ...
  always a = #5 ~a;
  // 3, 10, 13, 20, ...
  initial forever begin
    #3 b = 1;
    #7 b = 0;
  end
  // 5, 10, 15, 20, 26, 32, ...
  initial begin
    repeat (4) #5 c = ~c;
    forever #6 c = !c;
  end
  // 20, 21, 23, 24, 26, ...
  initial begin
    reset = 1;
    #20 reset = 0;
    forever begin
      d = 1;
      #1 d = 0;
      #2;
    end
  end
  // 2, 6, 7, 11, 12, ...
  initial begin
    #2;
    while (1) begin
      e = 1;
      #4 e = 0;
      #1;
    end
  end

  // 8, 16, 24, ... down first
  always #HALF f = !f;
  // 9, 18, 27, ... through a variable of the process
  initial begin
    automatic bit level = 0;
    forever begin
      #9 level = !level;
      g = level;
    end
  end

  always @(a) begin count[0]++; total[0] += $time; end
  always @(posedge b, negedge b) begin count[1]++; total[1] += $time; end
  always @(c) begin count[2]++; total[2] += $time; end
  always @(d) begin count[3]++; total[3] += $time; end
  always @(e) begin count[4]++; total[4] += $time; end
  always @(f) begin count[5]++; total[5] += $time; end
  always @(g) begin count[6]++; total[6] += $time; end

  initial begin
    #50 force forced = 1;
    #10 release forced;
  end
  initial begin
    #199;
    foreach (count[i]) $display("%0d %0d", count[i], total[i]);
    $display("%b %b", reset, forced);
    $finish;
  end
  // CHECK: 39 3900
  // CHECK-NEXT: 39 3860
  // CHECK-NEXT: 33 3240
  // CHECK-NEXT: 120 13080
  // CHECK-NEXT: 79 7919
  // CHECK-NEXT: 24 2400
  // CHECK-NEXT: 22 2277
  // CHECK-NEXT: 0 1
endmodule
