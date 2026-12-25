// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/d14.sv -o %t/d14.native && \
// RUN:   %t/d14.native | FileCheck %t/d14.sv && \
// RUN:   %t/d14.native +sleep | FileCheck %t/d14.sv && \
// RUN:   %t/d14.native +live | FileCheck %t/d14.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d14.sv -o %t/d14.bytecode && \
// RUN:   %t/d14.bytecode | FileCheck %t/d14.sv && \
// RUN:   %t/d14.bytecode +sleep | FileCheck %t/d14.sv && \
// RUN:   %t/d14.bytecode +live | FileCheck %t/d14.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/d02.sv -o %t/d02.native && \
// RUN:   %t/d02.native | FileCheck %t/d02.sv && \
// RUN:   %t/d02.native +live | FileCheck %t/d02.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d02.sv -o %t/d02.bytecode && \
// RUN:   %t/d02.bytecode | FileCheck %t/d02.sv && \
// RUN:   %t/d02.bytecode +live | FileCheck %t/d02.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/g07.sv -o %t/g07.native && \
// RUN:   %t/g07.native | FileCheck %t/g07.sv && \
// RUN:   %t/g07.native +sleep | FileCheck %t/g07.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g07.sv -o %t/g07.bytecode && \
// RUN:   %t/g07.bytecode | FileCheck %t/g07.sv && \
// RUN:   %t/g07.bytecode +sleep | FileCheck %t/g07.sv

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.4.2.4, 4.9.4).

//--- d14.sv
// Registers that nobody waits for; a process of the runtime sleeps or runs.
module top;
  bit clk;
  always #5 clk = ~clk;
  int r;
  logic [31:0] a=0, b=0, c=0, d=0;
  always @(posedge clk) begin
    if (a == 50) $finish;
    a <= a+1;
    b <= b+2;
    c <= c+3;
    d <= d+4;
  end
  task automatic tick;
    forever @(posedge clk) r++;
  endtask
  initial if ($test$plusargs("sleep")) fork begin #1000; r += 100; end join_none
  initial if ($test$plusargs("live")) fork tick(); join_none
  initial begin
    #201;
    $display("sum=%0d r=%0d",a+b+c+d,r);
    $finish;
  end
endmodule
// CHECK: sum=200 r=0{{$}}
// LIVE: sum=200 r=20{{$}}

//--- d02.sv
// Each register has a writer of its own.
module top;
  bit clk;
  always #5 clk = ~clk;
  int r;
  logic [31:0] q0 = 0;
  always @(posedge clk) q0 <= q0 + 1;
  logic [31:0] q1 = 0;
  always @(posedge clk) q1 <= q1 + 2;
  logic [31:0] q2 = 0;
  always @(posedge clk) q2 <= q2 + 3;
  logic [31:0] q3 = 0;
  always @(posedge clk) q3 <= q3 + 4;
  logic [31:0] q4 = 0;
  always @(posedge clk) q4 <= q4 + 5;
  logic [31:0] q5 = 0;
  always @(posedge clk) q5 <= q5 + 6;
  logic [31:0] q6 = 0;
  always @(posedge clk) q6 <= q6 + 7;
  logic [31:0] q7 = 0;
  always @(posedge clk) q7 <= q7 + 8;
  logic [31:0] q8 = 0;
  always @(posedge clk) q8 <= q8 + 9;
  logic [31:0] q9 = 0;
  always @(posedge clk) q9 <= q9 + 10;
  logic [31:0] q10 = 0;
  always @(posedge clk) q10 <= q10 + 11;
  logic [31:0] q11 = 0;
  always @(posedge clk) q11 <= q11 + 12;
  logic [31:0] q12 = 0;
  always @(posedge clk) q12 <= q12 + 13;
  logic [31:0] q13 = 0;
  always @(posedge clk) q13 <= q13 + 14;
  logic [31:0] q14 = 0;
  always @(posedge clk) q14 <= q14 + 15;
  logic [31:0] q15 = 0;
  always @(posedge clk) q15 <= q15 + 16;
  task automatic tick;
    forever @(posedge clk) r++;
  endtask
  initial if ($test$plusargs("live")) fork tick(); join_none
  initial begin
    #201;
    $display("q=%0d r=%0d",q0 + q1 + q2 + q3 + q4 + q5 + q6 + q7 + q8 + q9 + q10 + q11 + q12 + q13 + q14 + q15,r);
    $finish;
  end
endmodule
// CHECK: q=2720 r=0{{$}}
// LIVE: q=2720 r=20{{$}}

//--- g07.sv
// One of the registers has a reader.
module top;
  bit clk;
  int ticks, hits;
  logic [31:0] a=0, b=0, c=0, d=0;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    if (a == 50) $finish;
    a <= a+1;
    b <= b+2;
    c <= c+3;
    d <= d+4;
  end
  always @(d) if (d != 0) hits++;
  initial if ($test$plusargs("sleep")) fork begin #1000; ticks++; end join_none
  initial begin
    #201;
    $display("sum=%0d hits=%0d",a+b+c+d,hits);
    $finish;
  end
endmodule
// CHECK: sum=200 hits=20{{$}}
