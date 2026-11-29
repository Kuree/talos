// RUN: talos -O3 --vpi=off --mlir-timing --fallback-report=%t.fb %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: FileCheck %s --check-prefix=FB < %t.fb
// RUN: %t.exe > %t.out 2>&1
// RUN: FileCheck %s < %t.out

// IEEE 1800-2023 6.16, 21.2.1: a clocked process whose task appends to a
// string variable nothing waits on, compares it, measures it and prints it
// with %s runs in generated eval code: the string operators run inline and
// allocate through the activation's lazily entered GC lane. A string a process
// waits on still publishes each change (9.4.2), so its writer keeps a runtime
// checkpoint and the watcher sees every change.
module native_eval_string;
  logic clk = 0;
  int cycles = 0, changes = 0;
  string console = "", watched = "";
  byte unsigned mem [0:15];
  always #5 clk = ~clk;
  initial for (int i = 0; i < 16; i++) mem[i] = 8'(65 + i);
  task automatic emit(input int count);
    byte unsigned ch;
    for (int i = 0; i < count; i++) begin
      ch = mem[i];
      $write("%c", ch);
      console = {console, string'(ch)};
    end
  endtask
  // FB-NOT: "loc":"{{.*}}native-eval-string.sv:[[# @LINE + 1]]:
  always @(posedge clk) begin
    cycles <= cycles + 1;
    if (cycles % 4 == 3) emit(cycles % 7 + 1);
    if (cycles == 20) begin
      if (console != "ABCDAABCDEABABCDEF") $display("\nmismatch '%s'", console);
      $display("\nlen=%0d console=%s", console.len(), console);
      $finish;
    end
  end
  // FB: "detail":"simulation.ref.store","kind":"checkpoint","loc":"{{.*}}native-eval-string.sv:[[# @LINE + 1]]:3","owner":"{{[^"]*}}","reason":"runtime-state-access"
  always @(negedge clk) if (cycles % 5 == 0) watched = {watched, "w"};
  always @(watched) changes = changes + 1;
  final $display("final cycles=%0d changes=%0d watched=%s", cycles, changes,
                 watched);
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// PLAN: eval executor inventory: tier1={{[1-9][0-9]*}}
// CHECK: ABCDAABCDEABABCDEF
// CHECK-NEXT: len=18 console=ABCDAABCDEABABCDEF
// CHECK-NEXT: final cycles=20 changes=4 watched=wwww
