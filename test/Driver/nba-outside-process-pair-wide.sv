// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/e06.sv -o %t/e06.native && \
// RUN:   %t/e06.native | FileCheck %t/e06.sv && \
// RUN:   %t/e06.native +sleep | FileCheck %t/e06.sv && \
// RUN:   %t/e06.native +live | FileCheck %t/e06.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e06.sv -o %t/e06.bytecode && \
// RUN:   %t/e06.bytecode | FileCheck %t/e06.sv && \
// RUN:   %t/e06.bytecode +sleep | FileCheck %t/e06.sv && \
// RUN:   %t/e06.bytecode +live | FileCheck %t/e06.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/e07.sv -o %t/e07.native && \
// RUN:   %t/e07.native | FileCheck %t/e07.sv && \
// RUN:   %t/e07.native +sleep | FileCheck %t/e07.sv && \
// RUN:   %t/e07.native +live | FileCheck %t/e07.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e07.sv -o %t/e07.bytecode && \
// RUN:   %t/e07.bytecode | FileCheck %t/e07.sv && \
// RUN:   %t/e07.bytecode +sleep | FileCheck %t/e07.sv && \
// RUN:   %t/e07.bytecode +live | FileCheck %t/e07.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/e08.sv -o %t/e08.native && \
// RUN:   %t/e08.native | FileCheck %t/e08.sv && \
// RUN:   %t/e08.native +sleep | FileCheck %t/e08.sv && \
// RUN:   %t/e08.native +live | FileCheck %t/e08.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e08.sv -o %t/e08.bytecode && \
// RUN:   %t/e08.bytecode | FileCheck %t/e08.sv && \
// RUN:   %t/e08.bytecode +sleep | FileCheck %t/e08.sv && \
// RUN:   %t/e08.bytecode +live | FileCheck %t/e08.sv --check-prefix=LIVE

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.6, 9.4.2).

//--- e06.sv
// One register is wider than a word and becomes x.
module top;
  bit clk, a;
  logic [127:0] b = '0;
  int hits, ticks;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    a <= 1;
    b <= 'x;
  end
  always @(a or b) if (a && b[0] === 1'bx) hits++;
  initial if ($test$plusargs("sleep")) fork
    begin #1000; ticks += 100; end
  join_none
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #6;
    $display("a=%b b0=%b hits=%0d ticks=%0d",a,b[0],hits,ticks);
    $finish;
  end
endmodule
// CHECK: a=1 b0=x hits=1 ticks=0{{$}}
// LIVE: a=1 b0=x hits=1 ticks=1{{$}}

//--- e07.sv
// One update comes from a delayed assignment of another process.
module top;
  bit clk, a, b;
  int hits, ticks;
  always #5 clk = ~clk;
  always @(posedge clk) a <= 1;
  always @(a or b) if (a && b) hits++;
  initial b <= #5 1;
  initial if ($test$plusargs("sleep")) fork
    begin #1000; ticks += 100; end
  join_none
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #6;
    $display("a=%b b=%b hits=%0d ticks=%0d",a,b,hits,ticks);
    $finish;
  end
endmodule
// CHECK: a=1 b=1 hits=1 ticks=0{{$}}
// LIVE: a=1 b=1 hits=1 ticks=1{{$}}

//--- e08.sv
// One register is wider than a word.
module top;
  bit clk;
  logic [127:0] b = '0;
  bit a;
  int hits, ticks;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    b <= 128'd1;
    a <= 1;
  end
  always @(a or b) if (a && b[0]) hits++;
  initial if ($test$plusargs("sleep")) fork
    begin #1000; ticks += 100; end
  join_none
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #6;
    $display("a=%b b0=%b hits=%0d ticks=%0d",a,b[0],hits,ticks);
    $finish;
  end
endmodule
// CHECK: a=1 b0=1 hits=1 ticks=0{{$}}
// LIVE: a=1 b0=1 hits=1 ticks=1{{$}}
