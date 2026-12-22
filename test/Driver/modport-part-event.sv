// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s --implicit-check-not=r

// A process may wait for part of a variable that a modport expression or a ref
// port names (IEEE 1800-2023 9.4.2, 23.3.3.2, 25.5.4).
interface ifc;
  logic [15:0] v;
  int a[4];
  modport m(input .r(v[11:4]), input .e(a[2]));
endinterface
module sub(ifc.m p, ref logic [7:0] row[2]);
  always @(p.r) $display("%0t r %h", $time, p.r);
  always @(p.e) $display("%0t er %0d", $time, p.e);
  always @(row[1]) $display("%0t row %b", $time, row[1]);
endmodule
module top;
  ifc i();
  logic [7:0] rows[3][2];
  sub u(i, rows[2]);
  initial begin
    // CHECK: 1 r x5
    #1 i.v[7:4] = 5;
    // CHECK-NEXT: 3 r a5
    #1 i.v[0] = 1; i.a[1] = 1; rows[1][1] = 1;
    #1 i.v[11:8] = 'ha;
    // CHECK-NEXT: 4 er 7
    #1 i.a[2] = 7;
    // CHECK-NEXT: 5 row 0000001x
    #1 rows[2][1] = 8'b1x;
  end
endmodule
