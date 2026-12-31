// RUN: %talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: %talos -O3 -emit-llvm %s -o %t.ll
// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O0 --two-state %s -o %t.o0_2s && %t.o0_2s | FileCheck %s
// RUN: %talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: %talos -O3 --two-state %s -o %t.o3_2s && %t.o3_2s | FileCheck %s
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// Nonblocking assignments in unreachable branches (folded during two-state
// activation versioning or scalar range folding) must not fail ordered NBA
// queue verification, while reachable ordered NBAs to the same root still
// commit in source order (IEEE 1800-2023 4.6(b), 10.4.2).
// CHECK: ok r1=00000000000000000000000000000000000000000000000000000000000000000000000000a r2=0000000000000005_0000000000000005

module tb;
  logic clk = 0;
  int d;
  task show();
    forever begin
      d = d + 1;
      #1;
    end
  endtask
  initial show();
  always #6 clk = ~clk;

  bit [299:0] r1;
  bit k[4];
  logic o;
  always_ff @(posedge clk) begin
    if (o inside {8'd159}) begin
      r1[k[0] + 31 -: 32] <= 32'hdead_beef;
      r1 <= 0;
      r1 <= 0;
    end else begin
      r1 <= 0;
      r1[3:0] <= 4'ha;
    end
  end
  always_ff @(negedge clk) o <= d[2];

  bit [1:0][62:0] r2;
  logic sel = 0;
  genvar g;
  generate
    for (g = 0; g < 2; g++) begin : gen_u
      always_ff @(posedge clk) begin
        if (sel) begin
          for (int i = 0; i < 63; i++) begin
            if (i >= g) continue;
            r2[g][i +: 1] <= 1'b1;
          end
        end else begin
          r2[g] <= 63'd0;
          r2[g][3:0] <= 4'd5;
        end
      end
    end
  endgenerate

  initial begin
    #100;
    $display("ok r1=%h r2=%h_%h", r1, r2[1], r2[0]);
    $finish(0);
  end
endmodule
