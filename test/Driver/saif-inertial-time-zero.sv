// RUN: talos -O2 --two-state --vpi=off --saif=%t.saif %s -o %t
// RUN: %t
// RUN: FileCheck %s --input-file=%t.saif

module top;
  bit a;
  wire #4 declared;
  wire assigned;
  assign declared = a;
  assign #4 assigned = a;
  initial begin
    #0 a = 1;
    #1 a = 0;
    #10 $finish;
  end
endmodule

// CHECK-DAG: (assigned {{.*}}(IG 2)
// CHECK-DAG: (declared {{.*}}(IG 2)
