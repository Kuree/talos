// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=off %t/d07.sv -o %t/d07.native && \
// RUN:   %t/d07.native | FileCheck %t/d07.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d07.sv -o %t/d07.bytecode && \
// RUN:   %t/d07.bytecode | FileCheck %t/d07.sv
// RUN: talos -O3 --vpi=off %t/d09.sv -o %t/d09.native && \
// RUN:   %t/d09.native | FileCheck %t/d09.sv
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d09.sv -o %t/d09.bytecode && \
// RUN:   %t/d09.bytecode | FileCheck %t/d09.sv
// RUN: talos -O3 --vpi=off %t/d15.sv -o %t/d15.native && \
// RUN:   %t/d15.native | FileCheck %t/d15.sv && \
// RUN:   %t/d15.native +keep | FileCheck %t/d15.sv --check-prefix=KEEP
// RUN: talos -O3 --vpi=off --execution-tier=bytecode %t/d15.sv -o %t/d15.bytecode && \
// RUN:   %t/d15.bytecode | FileCheck %t/d15.sv && \
// RUN:   %t/d15.bytecode +keep | FileCheck %t/d15.sv --check-prefix=KEEP

// Generated code runs the clocked processes, the runtime the forked ones. The
// registers must reach every reader exactly once, whoever commits them (IEEE
// 1800-2023 4.4.2, 4.5).

//--- d07.sv
// The Re-Inactive and Re-NBA regions come before Active is entered again (4.4.2.6 to 4.4.2.8).
program automatic drive;
  initial begin
    @(posedge top.clk);
    top.kick = 1;
    top.p <= 1;
    #0;
    $display("during a=%b p=%b",top.a,top.p);
    #2;
  end
endprogram
module top;
  bit clk, kick, p, a;
  drive tb();
  always #5 clk = ~clk;
  always @(posedge kick) a <= p;
  initial begin
    #5;
    $strobe("end a=%b p=%b",a,p);
    #1;
    $display("next a=%b p=%b",a,p);
    $finish;
  end
endmodule
// CHECK: during a=0 p=0{{$}}
// CHECK-NEXT: end a=1 p=1{{$}}
// CHECK-NEXT: next a=1 p=1{{$}}

//--- d09.sv
// The same without #0.
program automatic drive;
  initial begin
    @(posedge top.clk);
    top.kick = 1;
    top.p <= 1;
    $display("during a=%b p=%b",top.a,top.p);
    #2;
  end
endprogram
module top;
  bit clk, kick, p, a;
  drive tb();
  always #5 clk = ~clk;
  always @(posedge kick) a <= p;
  initial begin
    #5;
    $strobe("end a=%b p=%b",a,p);
    #1;
    $display("next a=%b p=%b",a,p);
    $finish;
  end
endmodule
// CHECK: during a=0 p=0{{$}}
// CHECK-NEXT: end a=1 p=1{{$}}
// CHECK-NEXT: next a=1 p=1{{$}}

//--- d15.sv
// A pulse of the disable condition in one update cancels the attempt (16.12).
module top;
  bit clk, abort_attempt;
  bit launch = 1;
  int failures;
  always #5 clk = ~clk;
  always @(posedge clk) launch <= 0;
  always @(negedge clk) begin
    if (!$test$plusargs("keep")) begin
      abort_attempt <= 1;
      abort_attempt <= 0;
    end
  end
  assert property (@(posedge clk) disable iff (abort_attempt)
                   launch |=> 1'b0)
    else failures++;
  initial begin
    #16;
    $display("failures=%0d",failures);
    $finish;
  end
endmodule
// CHECK: failures=0{{$}}
// KEEP: failures=1{{$}}
