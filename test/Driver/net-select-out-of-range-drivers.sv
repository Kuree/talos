// RUN: talos -O3 %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s --check-prefix=TWO
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s --check-prefix=FOUR
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s --check-prefix=FOUR

// A driver of bits that do not exist drives nothing (IEEE 1800-2023 11.5.1),
// also if a switch connects nets of the design (28.8). A gate array splits its
// terminal before the missing bits are dropped (28.3.6).

module top;
  logic [3:0] d = 4'b0101;
  wire [7:0] n;
  uwire [3:0] u;
  wire side;
  assign n[9:8] = d[1:0];
  assign #1 n[11:10] = d[1:0];
  and (n[9], d[0], d[1]);
  bufif1 g[1:0](n[8:7], d[1:0], 1'b1);
  assign n[4:3] = d[3:2];
  tran (n[3], side);
  assign u[5:2] = d;
  assign u[1:0] = ~d[1:0];
  initial begin
    #5 $display("%b %b %b", n, side, u);
    d = 4'b1010;
    #5 $display("%b %b %b", n, side, u);
  end
endmodule

// FOUR: 1zz01zzz 1 0110
// FOUR-NEXT: 0zz10zzz 0 1001
// TWO: 10001000 1 0110
// TWO-NEXT: 00010000 0 1001
