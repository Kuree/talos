// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/d06.sv -o %t/d06.native && \
// RUN:   %t/d06.native | FileCheck %t/d06.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d06.sv -o %t/d06.bytecode && \
// RUN:   %t/d06.bytecode | FileCheck %t/d06.sv
// RUN: talos -O3 --vpi=off %t/d08.sv -o %t/d08.native && \
// RUN:   %t/d08.native | FileCheck %t/d08.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d08.sv -o %t/d08.bytecode && \
// RUN:   %t/d08.bytecode | FileCheck %t/d08.sv
// RUN: talos -O3 --vpi=off %t/g08.sv -o %t/g08.native && \
// RUN:   %t/g08.native +live | FileCheck %t/g08.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g08.sv -o %t/g08.bytecode && \
// RUN:   %t/g08.bytecode +live | FileCheck %t/g08.sv

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.6, 11.5.1).

//--- d06.sv
// b rises between the two updates of a (4.6, 9.4.2.3).
module top;
  bit clk, a, b;
  int hits;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    a <= 1;
    b <= 1;
    a <= 0;
  end
  initial @(posedge b iff a) hits++;
  initial begin
    #6;
    $display("a=%b b=%b hits=%0d",a,b,hits);
    $finish;
  end
endmodule
// CHECK: a=0 b=1 hits=1{{$}}

//--- d08.sv
// Three processes update parts of q one after the other.
module top;
  bit clk, go, ack;
  logic [3:0] q=0;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    q <= 4'b1001;
    go = 1;
  end
  initial fork
    begin
      @(posedge go);
      q[2:0] <= 3'bx10;
      ack = 1;
    end
  join_none
  always @(posedge ack) q[1:0] <= 2'b01;
  initial begin
    #6;
    $display("q=%b",q);
    $finish;
  end
endmodule
// CHECK: q=1x01{{$}}

//--- g08.sv
// A process of the runtime writes the other half of the register.
module top;
  bit clk, go;
  logic [7:0] q = 0;
  int ticks;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    q[3:0] <= q[3:0] + 1;
    go = ~go;
  end
  initial if ($test$plusargs("live")) fork
    begin
      @(go) q[7:4] = 4'b1xz0;
      @(go) q[7:4] = 4'b0110;
      #1000; ticks++;
    end
  join_none
  initial begin
    #6 $display("q=%b", q);
    #10 $display("q=%b", q);
    $finish;
  end
endmodule
// CHECK: q=1xz00001{{$}}
// CHECK-NEXT: q=01100010{{$}}
