// RUN: rm -rf %t && mkdir -p %t && cd %t
// RUN: talos -O3 %s -o %t/internal.sim
// RUN: %t/internal.sim | FileCheck %s
// RUN: FileCheck %s --check-prefix=VCD < %t/internal.vcd
// RUN: FileCheck %s --check-prefix=NAME < %t/internal.vcd

// IEEE 1800-2023 21.7.1.2: $dumpvars dumps the variables of the scope. The
// first procedure gets a private live bit, the second a clocked-control phase
// slot, and the assertions private cells shared with their disable actors.
// Only the compiler declares these; none is a variable of the module, so the
// dump lists exactly the seven declared ones.
// CHECK-NOT: fail
// CHECK: q=5 x=0 a=2
// VCD: $scope module dump_vcd_internal_state $end
// VCD-COUNT-7: $var reg
// VCD-NEXT: $upscope $end
// NAME-DAG: $var reg 1 {{.+}} clk $end
// NAME-DAG: $var reg 1 {{.+}} rst $end
// NAME-DAG: $var reg 1 {{.+}} c $end
// NAME-DAG: $var reg 1 {{.+}} x $end
// NAME-DAG: $var reg 8 {{.+}} q [7:0] $end
// NAME-DAG: $var reg 8 {{.+}} a [7:0] $end
// NAME-DAG: $var reg 8 {{.+}} n [7:0] $end

module dump_vcd_internal_state;
  logic clk = 0, rst = 1, c = 0, x = 0;
  logic [7:0] q = 0, a = 0, n = 0;
  always #5 clk = ~clk;
  always @(posedge clk) q = q + 8'd1;
  always @(posedge clk) begin
    c = ~c;
    n = n + 8'd1;
  end
  initial #12 rst = 0;
  assert property (@(posedge clk) disable iff (rst) c |-> ##1 !c)
    else $display("fail rise at %0t", $time);
  assert property (@(posedge clk) disable iff (rst) !c |-> ##1 c)
    else $display("fail fall at %0t", $time);
  initial begin
    @(q);
    x = 1;
  end
  initial begin
    @(posedge clk);
    a = 1;
    @(posedge clk);
    a = 2;
  end
  initial begin
    $dumpfile("internal.vcd");
    $dumpvars(0, dump_vcd_internal_state);
    #22 x = 0;
    #30 $display("q=%0d x=%b a=%0d", q, x, a);
    $finish;
  end
endmodule
