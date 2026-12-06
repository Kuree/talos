// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Array elements belong to the nested object, and rand_mode can disable
// elements, the array, or the handle (lrm-2023.txt:34395–34400,34427–34430,
// 36328–36350). A null handle has no contained variables or constraints.
module top;
  class Item;
    rand bit [7:0] data[4];
    bit [3:0] check_mask = '1;
    constraint contents {
      foreach (data[i]) if (check_mask[i]) data[i] == 10 + i;
    }
  endclass

  class Holder;
    rand Item payload = new;
  endclass

  class Deep;
    rand Holder mid = new;
  endclass

  Holder h = new;
  Deep deep = new;
  int solved;
  initial begin
    solved = h.randomize();
    $display("plain=%0d %0d %0d %0d %0d", solved, h.payload.data[0],
             h.payload.data[1], h.payload.data[2], h.payload.data[3]);
    h.payload.data[1] = 99;
    h.payload.check_mask[1] = 0;
    h.payload.data[1].rand_mode(0);
    solved = h.randomize();
    $display("element=%0d %0d %0d %0d %0d", solved, h.payload.data[0],
             h.payload.data[1], h.payload.data[2], h.payload.data[3]);
    h.payload.check_mask = 0;
    h.payload.data = '{1, 2, 3, 4};
    h.payload.data.rand_mode(0);
    solved = h.randomize();
    $display("array=%0d %0d %0d %0d %0d", solved, h.payload.data[0],
             h.payload.data[1], h.payload.data[2], h.payload.data[3]);
    h.payload.data.rand_mode(1);
    h.payload.rand_mode(0);
    solved = h.randomize();
    $display("handle=%0d %0d %0d %0d %0d", solved, h.payload.data[0],
             h.payload.data[1], h.payload.data[2], h.payload.data[3]);
    h.payload.rand_mode(1);
    h.payload = null;
    solved = h.randomize();
    $display("null=%0d", solved);
    deep.mid.payload.data[2] = 98;
    deep.mid.payload.check_mask[2] = 0;
    deep.mid.payload.data[2].rand_mode(0);
    solved = deep.randomize();
    $display("deep=%0d %0d %0d %0d %0d", solved, deep.mid.payload.data[0],
             deep.mid.payload.data[1], deep.mid.payload.data[2],
             deep.mid.payload.data[3]);
    $finish;
  end
endmodule

// CHECK: plain=1 10 11 12 13
// CHECK-NEXT: element=1 10 99 12 13
// CHECK-NEXT: array=1 1 2 3 4
// CHECK-NEXT: handle=1 1 2 3 4
// CHECK-NEXT: null=1
// CHECK-NEXT: deep=1 10 11 98 13
