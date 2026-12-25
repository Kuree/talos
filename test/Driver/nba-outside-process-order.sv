// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/d03.sv -o %t/d03.native && \
// RUN:   %t/d03.native | FileCheck %t/d03.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d03.sv -o %t/d03.bytecode && \
// RUN:   %t/d03.bytecode | FileCheck %t/d03.sv
// RUN: talos -O3 --vpi=off %t/d04.sv -o %t/d04.native && \
// RUN:   %t/d04.native | FileCheck %t/d04.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d04.sv -o %t/d04.bytecode && \
// RUN:   %t/d04.bytecode | FileCheck %t/d04.sv
// RUN: talos -O3 --vpi=off %t/d05.sv -o %t/d05.native && \
// RUN:   %t/d05.native | FileCheck %t/d05.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d05.sv -o %t/d05.bytecode && \
// RUN:   %t/d05.bytecode | FileCheck %t/d05.sv

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.6, 9.4.2).

//--- d03.sv
// The update issued at time 0 happens before the one issued at 15 (10.4.2).
module top;
  bit clk;
  logic [3:0] q=0;
  always #5 clk = ~clk;
  always @(posedge clk) q[2:1] <= 2'b01;
  initial fork
    begin
      q <= #15 4'b1101;
      @(posedge clk);
    end
  join_none
  initial begin
    #16;
    $display("q=%b",q);
    $finish;
  end
endmodule
// CHECK: q=1011{{$}}

//--- d04.sv
// Two updates of one process both happen, so q rises (4.6).
module top;
  bit clk, go;
  logic q=0;
  int hits;
  always #5 clk = ~clk;
  always @(posedge clk) begin
    q <= 1'b1;
    q <= 1'b0;
    go = 1;
  end
  initial fork
    begin
      @(posedge go);
      @(posedge q);
      hits++;
    end
  join_none
  initial begin
    #6;
    $display("q=%b hits=%0d",q,hits);
    $finish;
  end
endmodule
// CHECK: q=0 hits=1{{$}}

//--- d05.sv
// An x of a partial update reaches a reader in the next pass.
module top;
  bit clk;
  logic [3:0] q=0;
  logic copy=0;
  always #5 clk = ~clk;
  always @(posedge clk) q <= 4'b1001;
  initial fork
    begin
      @(posedge clk);
      @(posedge q[0]);
      q[2:0] <= 3'bx10;
      $strobe("end q=%b copy=%b",q,copy);
    end
  join_none
  always @(posedge q[1]) copy <= q[2];
  initial begin
    #6;
    $display("next q=%b copy=%b",q,copy);
    $finish;
  end
endmodule
// CHECK: end q=1x10 copy=x{{$}}
// CHECK-NEXT: next q=1x10 copy=x{{$}}
