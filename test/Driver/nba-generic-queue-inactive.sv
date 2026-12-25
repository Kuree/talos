// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off --nba-queue=generic %t/g01.sv -o %t/g01.generic && \
// RUN:   %t/g01.generic | FileCheck %t/g01.sv && \
// RUN:   %t/g01.generic +sleep | FileCheck %t/g01.sv

// A process that is ready in the Active region runs before one that continues
// after #0 (IEEE 1800-2023 4.4.2.3), also with the generic queue, where the
// process that uses #0 runs while the compiled schedule prepares its commit.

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
