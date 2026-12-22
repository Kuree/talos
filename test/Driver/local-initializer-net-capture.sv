// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A function or constructor that the initializer of an automatic variable
// calls (IEEE 1800-2023 6.21, 8.7) may read nets that the process itself does
// not use.
module top;
  logic [7:0] d = 10;
  wire [7:0] n = d;
  class Implicit;
    int value = n;
  endclass
  class Explicit;
    int value;
    function new(); value = n + 1; endfunction
  endclass
  function automatic int get(); return n + 2; endfunction
  initial begin
    #1;
    begin
      automatic Implicit a = new;
      automatic Explicit b = new;
      automatic int c = get();
      // CHECK: 10 11 12
      $display("%0d %0d %0d", a.value, b.value, c);
    end
    d = 20;
    #1;
    fork
      begin
        automatic Implicit a = new;
        automatic int c = get();
        // CHECK-NEXT: 20 22
        $display("%0d %0d", a.value, c);
      end
    join
    $finish(0);
  end
endmodule
