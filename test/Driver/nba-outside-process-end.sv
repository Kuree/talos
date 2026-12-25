// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/d11.sv -o %t/d11.native && \
// RUN:   %t/d11.native | FileCheck %t/d11.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d11.sv -o %t/d11.bytecode && \
// RUN:   %t/d11.bytecode | FileCheck %t/d11.sv
// RUN: talos -O3 --vpi=off %t/g02.sv -o %t/g02.native && \
// RUN:   %t/g02.native | FileCheck %t/g02.sv && \
// RUN:   %t/g02.native +sleep | FileCheck %t/g02.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g02.sv -o %t/g02.bytecode && \
// RUN:   %t/g02.bytecode | FileCheck %t/g02.sv && \
// RUN:   %t/g02.bytecode +sleep | FileCheck %t/g02.sv
// RUN: talos -O3 --vpi=off %t/g03.sv -o %t/g03.native && \
// RUN:   %t/g03.native | FileCheck %t/g03.sv && \
// RUN:   %t/g03.native +sleep | FileCheck %t/g03.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/g03.sv -o %t/g03.bytecode && \
// RUN:   %t/g03.bytecode | FileCheck %t/g03.sv && \
// RUN:   %t/g03.bytecode +sleep | FileCheck %t/g03.sv

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 9.4.2, 9.7).

//--- d11.sv
// The end of a process wakes await() in the same slot (9.7).
module top;
  bit clk;
  int q;
  always @(posedge clk) q <= q+1;
  process child;
  int done;
  int sample;
  always #5 clk = ~clk;
  initial begin
    child = process::self();
    @(posedge clk);
    sample = q + 1;
  end
  initial begin
    #1;
    child.await();
    done = 1;
  end
  initial begin
    #6;
    $display("sample=%0d done=%0d finished=%0d",sample,done,child.status()==process::FINISHED);
    $finish;
  end
endmodule
// CHECK: sample=1 done=1 finished=1{{$}}

//--- g02.sv
// The same for a process that waits for a register.
module top;
  bit clk, kick;
  int q, done, sample, idle;
  process child;
  always #5 clk = ~clk;
  always @(posedge clk) begin q <= q+1; kick <= 1; end
  initial begin
    child = process::self();
    @(posedge kick);
    sample = q;
  end
  initial if ($test$plusargs("sleep")) fork begin #1000; idle++; end join_none
  initial begin
    #1;
    child.await();
    done = 1;
  end
  initial begin
    #6;
    $display("sample=%0d done=%0d finished=%0d",sample,done,child.status()==process::FINISHED);
    $finish;
  end
endmodule
// CHECK: sample=1 done=1 finished=1{{$}}

//--- g03.sv
// A process waits for edges of two signals.
module top;
  bit clk, rst = 1;
  int hits, idle;
  always #5 clk = ~clk;
  always @(posedge clk or negedge rst)
    if (clk && !rst) hits++;
  initial if ($test$plusargs("sleep")) fork begin #1000; idle++; end join_none
  initial begin
    #7 rst = 0;
    #1 $display("hits=%0d", hits);
    #8 $display("hits=%0d", hits);
    $finish;
  end
endmodule
// CHECK: hits=1{{$}}
// CHECK-NEXT: hits=2{{$}}
