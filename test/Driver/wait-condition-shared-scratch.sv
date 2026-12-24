// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O2 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O2 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.3: two waits call one function that writes a module
// variable and reads it back. The write wakes the other wait, whose test must
// not come between the two: the first condition would read what the second one
// wrote, and its wait would go on although the condition is true.

module top;
  logic [7:0] scratch = 0, a = 0, b = 1;
  function logic big(logic [7:0] value);
    scratch = value + 1;
    return scratch > 5;
  endfunction
  initial begin wait (big(a)); $display("%0t a", $time); end
  initial begin wait (big(b)); $display("%0t b", $time); end
  initial begin
    #1 a = 2;
    #1 a = 7;
    #1 b = 8;
    #1 $display("done");
    $finish;
  end
endmodule

// CHECK: 2 a
// CHECK-NEXT: 3 b
// CHECK-NEXT: done
