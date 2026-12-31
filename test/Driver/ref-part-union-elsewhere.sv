// RUN: talos -O0 -emit-sim %s | FileCheck %s

// Only a ref argument that can refer to a union member with 2-state bits writes
// a part of it as a reference to just those bits, to keep the X and Z of the
// others. The call can be behind other subroutines. Other arguments write the
// whole variable (IEEE 1800-2023 6.11.2, 7.3, 13.5.2).
module top;
  typedef union { logic [7:0] raw; bit [7:0] bits; } word_t;
  word_t w;
  bit [7:0] plain;
  // CHECK-NOT: reference_path.aggregate_element
  // CHECK: argument_ref.store {{.*}}!simulation.argument_ref<!simulation.packed_array<7 : 0 x i1>>
  // CHECK: reference_path.aggregate_element
  // CHECK: argument_ref.store {{.*}}!simulation.argument_ref<!simulation.packed_array<7 : 6 x i1>>
  // CHECK-NOT: argument_ref.store
  function automatic void low(ref bit [7:0] d);
    d[1:0] = 1;
  endfunction
  function automatic void high(ref bit [7:0] d);
    d[7:6] = 1;
  endfunction
  function automatic void forward(ref bit [7:0] d);
    high(d);
  endfunction
  initial begin
    low(plain);
    forward(w.bits);
  end
endmodule
