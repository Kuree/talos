// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/g09.sv -o %t/g09.native && \
// RUN:   %t/g09.native | FileCheck %t/g09.sv && \
// RUN:   %t/g09.native +sleep | FileCheck %t/g09.sv && \
// RUN:   %t/g09.native +live | FileCheck %t/g09.sv --check-prefix=LIVE && \
// RUN:   %t/g09.native +ended | FileCheck %t/g09.sv --check-prefix=ENDED
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g09.sv -o %t/g09.bytecode && \
// RUN:   %t/g09.bytecode | FileCheck %t/g09.sv && \
// RUN:   %t/g09.bytecode +sleep | FileCheck %t/g09.sv && \
// RUN:   %t/g09.bytecode +live | FileCheck %t/g09.sv --check-prefix=LIVE && \
// RUN:   %t/g09.bytecode +ended | FileCheck %t/g09.sv --check-prefix=ENDED
// RUN: talos -O3 --vpi=off %t/d12.sv -o %t/d12.native && \
// RUN:   %t/d12.native | FileCheck %t/d12.sv && \
// RUN:   %t/d12.native +live | FileCheck %t/d12.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d12.sv -o %t/d12.bytecode && \
// RUN:   %t/d12.bytecode | FileCheck %t/d12.sv && \
// RUN:   %t/d12.bytecode +live | FileCheck %t/d12.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/g06.sv -o %t/g06.native && \
// RUN:   %t/g06.native | FileCheck %t/g06.sv && \
// RUN:   %t/g06.native +sleep | FileCheck %t/g06.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g06.sv -o %t/g06.bytecode && \
// RUN:   %t/g06.bytecode | FileCheck %t/g06.sv && \
// RUN:   %t/g06.bytecode +sleep | FileCheck %t/g06.sv

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.4.2.4, 9.4.2).

//--- g09.sv
// The process of the runtime can also have ended.
module top;
  bit clk;
  int r, n;
  logic [31:0] a=0, b=0, c=0, d=0;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    if (a == '1) $finish;
    a <= a+1;
    b <= b+2;
    c <= c+3;
    d <= d+4;
  end
  initial if ($test$plusargs("sleep")) fork begin #1000000000; r+=100; end join_none
  initial if ($test$plusargs("live")) fork forever @(posedge clk) r++; join_none
  initial if ($test$plusargs("ended")) fork begin #2; r+=100; end join_none
  initial begin
    if (!$value$plusargs("n=%d",n)) n=20;
    #(10*n+1);
    $display("sum=%0d r=%0d",a+b+c+d,r);
    $finish;
  end
endmodule
// CHECK: sum=200 r=0{{$}}
// LIVE: sum=200 r=20{{$}}
// ENDED: sum=200 r=100{{$}}

//--- d12.sv
// A reader waits for one edge only (9.4.2).
module top;
  bit clk, div;
  int rises, r;
  always #5 clk = ~clk;
  always @(posedge clk) div <= ~div;
  always @(posedge div) rises <= rises + 1;
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) r++;
  join_none
  initial begin
    #36;
    $display("div=%b rises=%0d r=%0d",div,rises,r);
    $finish;
  end
endmodule
// CHECK: div=0 rises=2 r=0{{$}}
// LIVE: div=0 rises=2 r=4{{$}}

//--- g06.sv
// An initial procedure runs once (9.2.1).
module top;
  bit clk, a;
  int seen, idle;
  always #5 clk = ~clk;
  always @(posedge clk) a <= ~a;
  initial @(a) seen++;
  initial if ($test$plusargs("sleep")) fork begin #1000; idle++; end join_none
  initial begin
    #36;
    $display("seen=%0d a=%b",seen,a);
    $finish;
  end
endmodule
// CHECK: seen=1 a=0{{$}}
