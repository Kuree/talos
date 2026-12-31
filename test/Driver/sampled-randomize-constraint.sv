// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The function of state supplies its sampled value before solving.
// The caller waits for the selected element (IEEE 1800-2023 18.5.11,
// 18.12, 9.2.2.2.1, 16.5.1).
module top;
  bit data[80], y;
  int runs;
  function automatic bit selected();
    return $sampled(data[67]);
  endfunction
  always_comb begin
    automatic bit r;
    void'(std::randomize(r) with {r == selected();});
    y = r;
    runs++;
  end
  initial begin
    #1 data[78] = 1;
    #1;
    #1 data[67] = 1;
    #0 $display("%0d %b", runs, y);
    #1 #0 $display("%0d %b", runs, y);
  end
endmodule

// CHECK: 1 0
// CHECK-NEXT: 2 1
