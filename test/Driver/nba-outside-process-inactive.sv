// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/d10.sv -o %t/d10.native && \
// RUN:   %t/d10.native | FileCheck %t/d10.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d10.sv -o %t/d10.bytecode && \
// RUN:   %t/d10.bytecode | FileCheck %t/d10.sv
// RUN: talos -O3 --vpi=off %t/d13.sv -o %t/d13.native && \
// RUN:   %t/d13.native | FileCheck %t/d13.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d13.sv -o %t/d13.bytecode && \
// RUN:   %t/d13.bytecode | FileCheck %t/d13.sv
// RUN: talos -O3 --vpi=off %t/g01.sv -o %t/g01.native && \
// RUN:   %t/g01.native | FileCheck %t/g01.sv && \
// RUN:   %t/g01.native +sleep | FileCheck %t/g01.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g01.sv -o %t/g01.bytecode && \
// RUN:   %t/g01.bytecode | FileCheck %t/g01.sv && \
// RUN:   %t/g01.bytecode +sleep | FileCheck %t/g01.sv

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.4.2.3, 9.4.1).

//--- d10.sv
// A process waits for an edge and then for a delay.
module top;
  bit clk;
  int q;
  always @(posedge clk) q <= q+1;
  int n;
  always #5 clk = ~clk;
  task automatic t;
    forever begin
      @(posedge clk);
      n++;
      #12;
    end
  endtask
  initial t();
  initial begin
    #46;
    $display("n=%0d q=%0d",n,q);
    $finish;
  end
endmodule
// CHECK: n=3 q=5{{$}}

//--- d13.sv
// Active work comes before #0, and #0 before the update (4.4.2.2 to 4.4.2.4).
module top;
  bit clk, x, y, z;
  always #5 clk = ~clk;
  always @(posedge x) y = 1;
  always @(posedge clk) z <= ~z;
  initial fork
    begin
      @(posedge clk);
      x = 1;
      #0;
      $display("inactive y=%b z=%b",y,z);
    end
  join_none
  initial begin
    #6;
    $display("next y=%b z=%b",y,z);
    $finish;
  end
endmodule
// CHECK: inactive y=1 z=0{{$}}
// CHECK-NEXT: next y=1 z=1{{$}}

//--- g01.sv
// Active work comes before #0 (4.4.2.3).
module top;
  bit clk, a;
  int hits, count, idle;
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(a) hits++;
  initial if ($test$plusargs("sleep")) fork
    begin #1000; idle++; end
  join_none
  initial fork
    begin
      @(posedge clk);
      a = 1;
      #0;
      $display("first=%0d", hits);
      a = 0;
    end
  join_none
  initial begin
    #6;
    $display("hits=%0d count=%0d",hits,count);
    $finish;
  end
endmodule
// CHECK: first=1{{$}}
// CHECK-NEXT: hits=2 count=1{{$}}
