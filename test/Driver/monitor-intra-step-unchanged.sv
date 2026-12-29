// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck --implicit-check-not='{{^[MF] }}' %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck --implicit-check-not='{{^[MF] }}' %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck --implicit-check-not='{{^[MF] }}' %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck --implicit-check-not='{{^[MF] }}' %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck --implicit-check-not='{{^[MF] }}' %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck --implicit-check-not='{{^[MF] }}' %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck --implicit-check-not='{{^[MF] }}' %s

// IEEE 1800-2023 4.4.2.9, 21.2.3, 21.3.2: $monitor and $fmonitor compare their
// arguments at the end of each time step in the Postponed region, so a value
// that changes and returns to its previous value within one time step produces
// no display across all tiers, schedulers, and argument kinds.
module top;
  bit clk;
  always #5 clk = !clk;

  class Box;
    int p = 1;
    function int get();
      return p;
    endfunction
  endclass

  Box c = new;
  int v = 1, n;
  string s = "a";

  function int fv();
    return v;
  endfunction

  always @(posedge clk) begin
    n <= n + 1;
    v = 9;
    c.p = 9;
    s = "z";
    v = 1;
    c.p = 1;
    s = "a";
    if (n == 3) begin
      v = 4;
      c.p = 4;
      s = "b";
    end
  end

  initial begin
    $monitor("M %0t %0d", $time, v);
    $fmonitor(32'h8000_0001, "F %0t %0d %0d %s", $time, fv(), c.get(), s);
    #20 $display("T=20");
    #20 $display("T=40");
    #10 $display("T=50");
    #10 $finish(0);
  end
endmodule

// CHECK-DAG: M 0 1
// CHECK-DAG: F 0 1 1 a
// CHECK: T=20
// CHECK-DAG: M 35 4
// CHECK-DAG: F 35 4 4 b
// CHECK: T=40
// CHECK-DAG: M 45 1
// CHECK-DAG: F 45 1 1 a
// CHECK: T=50
