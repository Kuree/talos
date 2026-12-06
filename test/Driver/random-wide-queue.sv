// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// Integral queue elements of any width can participate in foreach
// constraints (lrm-2023.txt:34395–34405,35141–35157).
module top;
  class C;
    rand bit [79:0] wide[$];
    rand bit [7:0] narrow[$];
    constraint values {
      wide.size() == 2;
      narrow.size() == 2;
      foreach (wide[i]) wide[i] == 80'h123456789abcdef12345 + i;
      foreach (narrow[i]) narrow[i] == 40 + i;
    }
  endclass

  C c = new;
  initial begin
    if (!c.randomize())
      $fatal(1, "queue solve failed");
    $display("wide=%0d %h %h", c.wide.size(), c.wide[0], c.wide[1]);
    $display("narrow=%0d %0d %0d", c.narrow.size(), c.narrow[0], c.narrow[1]);
    $finish;
  end
endmodule

// CHECK: wide=2 123456789abcdef12345 123456789abcdef12346
// CHECK-NEXT: narrow=2 40 41
