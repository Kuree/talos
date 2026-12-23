// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// always_comb waits for each virtual interface of an array or structure that
// it reads a member through, also where it reads another element by itself
// (IEEE 1800-2023 9.2.2.2.1, 11.5.3, 25.9), and for an index of the array.

interface bus;
  int data;
  logic [7:0] bits;
  int list[$];
endinterface

module top;
  bus one(), two();
  typedef struct {
    virtual bus left, right;
  } pair;
  virtual bus array[2], grid[2][2];
  pair both;
  logic [1:0] index = 2'b10;
  int y[8];

  always_comb y[0] = array[0] == null ? 0 : array[1].data;
  always_comb y[1] = array[0] == null ? 0 : array[1].bits[3:0];
  always_comb y[2] = both.left == null ? 0 : both.right.data;
  always_comb y[3] = grid[0][0] == null ? 0 : grid[1][1].data;
  always_comb y[4] = array[0] == null || index[0] ? 0 : array[index[1]].data;
  always_comb y[5] = array[0] == null ? 0 : array[1].list.size();
  always_latch if (array[0] != null) y[6] = array[1].data;
  always @* y[7] = array[0] == null ? 0 : array[1].data;

  task show;
    #1 foreach (y[i]) $write("%0d ", y[i]);
    $display;
  endtask

  initial begin
    one.data = 1;
    one.bits = 8'h11;
    one.list = '{1};
    two.data = 2;
    two.bits = 8'h22;
    two.list = '{1, 2};
    array[1] = two;
    both.right = two;
    grid[1][1] = two;
    #1 array[0] = one;
    both.left = one;
    grid[0][0] = one;
    // CHECK: 2 2 2 2 2 2 2 2
    show;
    array[1] = one;
    both.right = one;
    grid[1][1] = one;
    // CHECK-NEXT: 1 1 1 1 1 1 1 1
    show;
    array[1] = two;
    index = 2'b00;
    // CHECK-NEXT: 2 2 1 1 1 2 2 2
    show;
    index = 2'b10;
    // CHECK-NEXT: 2 2 1 1 2 2 2 2
    show;
    two.data = 5;
    two.bits = 8'h55;
    void'(two.list.pop_front());
    // CHECK-NEXT: 5 5 1 1 5 1 5 5
    show;
    $finish(0);
  end
endmodule
