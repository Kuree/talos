// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/e03.sv -o %t/e03.native && \
// RUN:   %t/e03.native | FileCheck %t/e03.sv && \
// RUN:   %t/e03.native +live | FileCheck %t/e03.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e03.sv -o %t/e03.bytecode && \
// RUN:   %t/e03.bytecode | FileCheck %t/e03.sv && \
// RUN:   %t/e03.bytecode +live | FileCheck %t/e03.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/e04.sv -o %t/e04.native && \
// RUN:   %t/e04.native | FileCheck %t/e04.sv && \
// RUN:   %t/e04.native +sleep | FileCheck %t/e04.sv && \
// RUN:   %t/e04.native +live | FileCheck %t/e04.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e04.sv -o %t/e04.bytecode && \
// RUN:   %t/e04.bytecode | FileCheck %t/e04.sv && \
// RUN:   %t/e04.bytecode +sleep | FileCheck %t/e04.sv && \
// RUN:   %t/e04.bytecode +live | FileCheck %t/e04.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/e09.sv -o %t/e09.native && \
// RUN:   %t/e09.native | FileCheck %t/e09.sv && \
// RUN:   %t/e09.native +sleep | FileCheck %t/e09.sv && \
// RUN:   %t/e09.native +live | FileCheck %t/e09.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e09.sv -o %t/e09.bytecode && \
// RUN:   %t/e09.bytecode | FileCheck %t/e09.sv && \
// RUN:   %t/e09.bytecode +sleep | FileCheck %t/e09.sv && \
// RUN:   %t/e09.bytecode +live | FileCheck %t/e09.sv --check-prefix=LIVE

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.6, 9.4.2).

//--- e03.sv
// The reader sees both updates, or runs before the second one: it counts once.
module top;
  bit clk, a, b;
  int hits, ticks, seen;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    a <= 1;
    b <= 1;
  end
  always @(a or b) if (a && b) hits++;
  always @(posedge b) seen++;
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #6;
    $display("a=%b b=%b hits=%0d ticks=%0d seen=%0d",a,b,hits,ticks,seen);
    $finish;
  end
endmodule
// CHECK: a=1 b=1 hits=1 ticks=0 seen=1{{$}}
// LIVE: a=1 b=1 hits=1 ticks=1 seen=1{{$}}

//--- e04.sv
// The same with the updates in the other order.
module top;
  bit clk, a, b;
  int hits, ticks, seen;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    b <= 1;
    a <= 1;
  end
  always @(a or b) if (a && b) hits++;
  always @(posedge b) seen++;
  initial if ($test$plusargs("sleep")) fork
    begin #1000; ticks += 100; end
  join_none
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #6;
    $display("a=%b b=%b hits=%0d ticks=%0d seen=%0d",a,b,hits,ticks,seen);
    $finish;
  end
endmodule
// CHECK: a=1 b=1 hits=1 ticks=0 seen=1{{$}}
// LIVE: a=1 b=1 hits=1 ticks=1 seen=1{{$}}

//--- e09.sv
// Both updates are computed from the old value.
module top;
  bit clk, a = 1, b;
  int hits, ticks, seen;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    b <= ~a;
    a <= ~a;
  end
  always @(a or b) if (a && b) hits++;
  always @(posedge b) seen++;
  initial if ($test$plusargs("sleep")) fork
    begin #1000; ticks += 100; end
  join_none
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #16;
    $display("a=%b b=%b hits=%0d ticks=%0d seen=%0d",a,b,hits,ticks,seen);
    $finish;
  end
endmodule
// CHECK: a=1 b=1 hits=1 ticks=0 seen=1{{$}}
// LIVE: a=1 b=1 hits=1 ticks=2 seen=1{{$}}
