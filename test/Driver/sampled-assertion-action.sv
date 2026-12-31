// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The predicate adds sensitivity. The action reads its sample only when
// the assertion runs, also in a called function (IEEE 1800-2023 9.2.2.2.1).
module top;
  bit data, en = 1;
  int runs, y;
  function automatic bit get_data();
    return $sampled(data);
  endfunction
  function automatic void check_it();
    assert (en) y = get_data(); else y = -1;
  endfunction
  always_comb begin
    check_it();
    runs++;
  end
  initial begin
    #1 data = 1;
    #2 #0 $display("%0d %0d", runs, y);
    #1 en = 0;
    #1 en = 1;
    #0 $display("%0d %0d", runs, y);
  end
endmodule

// CHECK: 1 0
// CHECK-NEXT: 3 1
