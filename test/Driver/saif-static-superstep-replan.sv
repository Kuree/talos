// RUN: talos -O0 --saif=%t.saif --fallback-report=%t.json %s -o %t.exe
// RUN: FileCheck %s --check-prefix=FALLBACK --input-file=%t.json
// RUN: %t.exe | FileCheck %s
// RUN: FileCheck %s --check-prefix=SAIF --input-file=%t.saif

// SAIF, like toggle coverage, needs every committed transition, so the auto
// scheduler declines the eval form. Static supersteps are then planned for the
// AOT admission, which admits the initial procedure that finishes after a
// clock wait.

// FALLBACK: "kind":"eval-disabled"{{.*}}"reason":"transition-observers"
// CHECK: q=2
// SAIF: (INSTANCE top
// SAIF: (clk (T0 3000000) (T1 2000000) (TX 0) (TZ 0) (TC 5))
module top;
  logic clk = 0;
  logic [7:0] q = 0;
  always #1 clk = ~clk;
  always_ff @(posedge clk) q <= q + 1;
  initial begin
    repeat (3) @(posedge clk);
    $display("q=%0d", q);
    $finish;
  end
endmodule
