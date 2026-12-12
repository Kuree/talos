// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-callback.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 --vpi=full %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines
// RUN: %t.exe +hold | FileCheck %s --check-prefix=HOLD --match-full-lines
// RUN: %t.exe +deposit | FileCheck %s --check-prefix=HOLD --match-full-lines

module leaf(inout wire v);
endmodule

module top;
  import "DPI-C" context function void install(input int deposit, input int hold);
  bit d;
  wire [1:0] #6 q;
  assign q[0] = d;
  assign q[1] = 0;
  leaf u(q[0]);
  wire [1:0] r;
  assign r = {1'b0, d};
  leaf w(r[0]);
  initial begin
    bit deposit;
    deposit = $test$plusargs("deposit");
    #8 install(deposit, $test$plusargs("hold"));
    #2 d = 1;
    #7 if (deposit) $display("end %b %b", r, w.v);
       else $display("end %b %b", q, u.v);
  end
endmodule
// CHECK: child 1
// CHECK-NEXT: child 0
// CHECK-NEXT: child 1
// CHECK-NEXT: end 01 1
// HOLD: child 1
// HOLD-NEXT: child 0
// HOLD-NEXT: end 00 0
