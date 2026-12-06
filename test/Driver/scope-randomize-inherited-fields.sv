// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Scope randomization of an instance field uses the calling method's
// receiver (lrm-2023.txt:11705–11709,36569–36582).
module top;
  class Base;
    int x, y;

    function void select_values(int input_value);
      int local_value;
      if (!std::randomize(x) with { x == 21; })
        $fatal(1, "single field scope randomization failed");
      $display("input=%0d first=%0d", input_value, x);
      if (!std::randomize(x, y) with { x == input_value; y == x + 1; })
        $fatal(1, "two field scope randomization failed");
      $display("input=%0d pair=%0d,%0d", input_value, x, y);
      if (!std::randomize(x, local_value) with {
        local_value == input_value + 10;
        x == local_value + 1;
      })
        $fatal(1, "mixed scope randomization failed");
      $display("input=%0d mixed=%0d,%0d", input_value, x, local_value);
    endfunction
  endclass

  class Derived extends Base;
  endclass

  Base direct = new;
  Derived inherited = new;
  initial begin
    direct.select_values(3);
    inherited.select_values(8);
    $display("outside=%0d,%0d", direct.x, inherited.x);
    $finish;
  end
endmodule

// CHECK: input=3 first=21
// CHECK-NEXT: input=3 pair=3,4
// CHECK-NEXT: input=3 mixed=14,13
// CHECK-NEXT: input=8 first=21
// CHECK-NEXT: input=8 pair=8,9
// CHECK-NEXT: input=8 mixed=19,18
// CHECK-NEXT: outside=14,19
