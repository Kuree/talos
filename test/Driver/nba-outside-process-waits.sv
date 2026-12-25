// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/e01.sv -o %t/e01.native && \
// RUN:   %t/e01.native | FileCheck %t/e01.sv && \
// RUN:   %t/e01.native +live | FileCheck %t/e01.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e01.sv -o %t/e01.bytecode && \
// RUN:   %t/e01.bytecode | FileCheck %t/e01.sv && \
// RUN:   %t/e01.bytecode +live | FileCheck %t/e01.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/e02.sv -o %t/e02.native && \
// RUN:   %t/e02.native | FileCheck %t/e02.sv && \
// RUN:   %t/e02.native +live | FileCheck %t/e02.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e02.sv -o %t/e02.bytecode && \
// RUN:   %t/e02.bytecode | FileCheck %t/e02.sv && \
// RUN:   %t/e02.bytecode +live | FileCheck %t/e02.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off %t/e05.sv -o %t/e05.native && \
// RUN:   %t/e05.native | FileCheck %t/e05.sv && \
// RUN:   %t/e05.native +live | FileCheck %t/e05.sv --check-prefix=LIVE
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/e05.sv -o %t/e05.bytecode && \
// RUN:   %t/e05.bytecode | FileCheck %t/e05.sv && \
// RUN:   %t/e05.bytecode +live | FileCheck %t/e05.sv --check-prefix=LIVE

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.4.2.4, 9.4.2).

//--- e01.sv
// An always procedure reads the register.
module top;
  bit clk;
  always #5 clk = ~clk;
  logic [31:0] q = 0;
  logic [31:0] y;
  int ticks;
  always @(posedge clk) begin
    if (q == 50) $finish;
    q <= q + 1;
  end
  always @(q) y = q + 7;
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
  join_none
  initial begin
    #36;
    $display("q=%0d y=%0d ticks=%0d", q, y, ticks);
    $finish;
  end
endmodule
// CHECK: q=4 y=11 ticks=0{{$}}
// LIVE: q=4 y=11 ticks=4{{$}}

//--- e02.sv
// A task starts to wait for the register through a reference in the same slot.
module top;
  bit clk, go;
  always #5 clk = ~clk;
  logic [31:0] q = 0;
  int hits, ticks;
  always @(posedge clk) begin
    if (q == 50) $finish;
    q <= q + 1;
    go = 1;
  end
  task automatic watch(ref logic [31:0] v);
    @(v) hits++;
  endtask
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
    begin @(posedge go); watch(q); end
  join_none
  initial begin
    #6;
    $display("q=%0d hits=%0d ticks=%0d", q, hits, ticks);
    $finish;
  end
endmodule
// CHECK: q=1 hits=0 ticks=0{{$}}
// LIVE: q=1 hits=1 ticks=1{{$}}

//--- e05.sv
// A process starts to wait for the register in the same slot.
module top;
  bit clk, go;
  int hits, ticks;
  logic [31:0] q = 0;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    if (q == 50) $finish;
    q <= q + 1;
    go = 1;
  end
  initial if ($test$plusargs("live")) fork
    forever @(posedge clk) ticks++;
    begin @(posedge go); @(q) hits++; end
  join_none
  initial begin
    #6;
    $display("q=%0d hits=%0d ticks=%0d",q,hits,ticks);
    $finish;
  end
endmodule
// CHECK: q=1 hits=0 ticks=0{{$}}
// LIVE: q=1 hits=1 ticks=1{{$}}
