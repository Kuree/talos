// RUN: talos -O3 --vpi=off --top=top --mlir-timing %s -o %t 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t | diff -u --strip-trailing-cr %S/Inputs/native-clocked-constant-string.out -
// RUN: talos -O0 --execution-tier=bytecode --top=top %s -o %t.bc
// RUN: %t.bc | diff -u --strip-trailing-cr %S/Inputs/native-clocked-constant-string.out -
// RUN: talos -O3 --vpi=off --top=top -emit-sim %s -o - | FileCheck %s --check-prefix=IR

module watch_counter #(parameter string LABEL = "", EMPTY = "") (input bit clk, input int count);
  always @(posedge clk)
    if (count == 2)
      $display("[%16s] [%s] [%s] count=%0d", LABEL, LABEL, EMPTY, count);
endmodule

module top;
  bit clk;
  int count;
  // LRM 6.16 removes zero bytes in a literal converted to string. Once
  // consumed by %s, the percent in the parameter is data (21.2.1.7).
  watch_counter #(.LABEL("long\000_bank%0d"), .EMPTY("\000")) watch(clk, count);
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  initial begin
    repeat (5) @(negedge clk);
    $finish;
  end
endmodule

// PLAN: native eligibility: eligible=1 fully_eligible=1
// IR: simulation.display
// IR-SAME: flags = [0, 0, 0, 0, 1]
// IR-SAME: !simulation.bytes, !simulation.bytes, !simulation.bytes, !simulation.bytes, i32
