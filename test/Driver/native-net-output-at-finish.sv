// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe +trace=%t.trace | FileCheck %s --implicit-check-not=late
// RUN: FileCheck %s --check-prefix=FILE --implicit-check-not=late < %t.trace

// Active processes may run in either order (IEEE 1800-2023 4.7). The net
// reader that prints on the same edge as a possible $finish keeps its
// checkpoint. Output before $finish reaches the file, and only the final
// procedure prints after it (4.6, 20.2, 9.2.3).
module top;
  bit clk, req;
  int n, fd;
  wire [31:0] w = n + 1;
  wire [31:0] f = w ^ 42;
  always #5 clk = ~clk;
  initial begin
    #1 force req = 1;
    #16 release req;
  end
  always @(posedge clk) n <= w;
  initial begin
    string path;
    void'($value$plusargs("trace=%s", path));
    fd = $fopen(path, "w");
  end
  always @(posedge clk) begin
    $fwrite(fd, "wrote %0d\n", f);
    $display("peer %0d", f);
  end
  always @(posedge clk) if (n == 4) begin
    $fwrite(fd, "last %0d\n", n);
    $display("last %0d", n);
    $finish;
    $display("late");
    $fwrite(fd, "late\n");
  end
  initial #50 $display("late");
  final $display("final %0d", n);
endmodule

// PLAN: talos eval executor inventory: tier1=2 tier2=0 runtime_checkpoints=1
// CHECK: peer 43
// CHECK-NEXT: peer 40
// CHECK-NEXT: peer 41
// CHECK-NEXT: peer 46
// CHECK: last 4
// CHECK-NEXT: final 4
// CHECK-NOT: peer
// FILE: wrote 43
// FILE-NEXT: wrote 40
// FILE-NEXT: wrote 41
// FILE-NEXT: wrote 46
// FILE: last 4
// FILE-NOT: wrote
