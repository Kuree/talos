// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2: a handle that a called function only
// assigns through adds nothing to the implicit sensitivity of always_comb and
// always_latch, nor to that of @*.

class Box; bit value; endclass

module top;
  Box first = new, second = new, handle = first;
  bit data;
  int combs, latches, stars;
  function automatic void comb(); handle.value = data; combs++; endfunction
  function automatic void latch(); handle.value = data; latches++; endfunction
  function automatic void star(input bit value); handle.value = value; stars++; endfunction
  always_comb comb();
  always_latch latch();
  always @* star(data);
  initial begin
    #1 $display("start %0d %0d %0d", combs, latches, stars);
    handle = second;
    #1 $display("handle %0d %0d %0d", combs, latches, stars);
    data = 1;
    #1 $display("data %0d %0d %0d %0d %0d", combs, latches, stars, first.value, second.value);
    $finish(0);
  end
endmodule

// CHECK: start 1 1 0
// CHECK-NEXT: handle 1 1 0
// CHECK-NEXT: data 2 2 1 0 1
