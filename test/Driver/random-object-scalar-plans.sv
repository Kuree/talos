// RUN: talos -O0 -emit-sim %s | FileCheck %s --check-prefix=SIM
// RUN: talos -O3 %s -o %t
// RUN: %t --seed=7 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc --seed=7 | FileCheck %s

// IEEE 1800-2023 18.4, 18.5.8. A scalar recursive handle can select a
// derived object, including the receiver. Solve the selected graph together
// and preserve the inline constraint's reference to its caller.
module top;
  class A;
    rand A link;
    rand bit [3:0] v;
  endclass
  class B extends A;
    rand bit [3:0] w;
    constraint c { w == v + 1; }
  endclass
  B b = new;
  initial begin
    b.link = b;
    for (int i = 2; i < 4; ++i) begin
      $write("%0d ", b.randomize() with { link.v == i; });
      $display("%0d %0d %0b", b.v, b.w, b.link == b);
    end
  end
endmodule
// SIM: simulation.func private @{{.*}}.$randomize.
// SIM: simulation.random.solve
// SIM: simulation.call @{{.*}}.$randomize.0(
// CHECK: 1 2 3 1
// CHECK-NEXT: 1 3 4 1
