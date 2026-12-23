// RUN: %target_clang %target_pic -c %S/Inputs/vpi-port-nested-select.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full --execution-tier=native -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 37.14, 37.17, 37.19: the vpiHighConn of a port connected to
// a[i][j] is one var select of the array with an index for each dimension,
// also where two are the same variable, and that of a port connected to s.f is
// the member variable. Both were NULL.
module input_leaf(input int value);
endmodule
module ref_leaf(ref int value);
endmodule

module top;
  int matrix[2][3];
  int cube[2][2][1:3];
  struct { int count; logic [7:0] flags; } state;
  int row = 1;

  input_leaf element(matrix[0][1]);
  input_leaf deep(cube[1][0][3]);
  input_leaf dynamic_(matrix[row][row + 1]);
  input_leaf outside(matrix[row][row + 2]);
  input_leaf repeated(cube[row][0][row]);
  input_leaf member(state.count);
  input_leaf sum(state.count + matrix[0][1]);
  ref_leaf ref_element(matrix[1][0]);
  ref_leaf ref_member(state.count);

  import "DPI-C" context function void walk();
  initial begin
    matrix[0][1] = 3;
    matrix[1][2] = 12;
    matrix[1][0] = 10;
    cube[1][0][3] = 103;
    cube[1][0][1] = 101;
    state.count = 5;
    #1 walk();
    row = 0;
    #1 walk();
  end
endmodule

// CHECK: element: VarSelect top.matrix[0][1] = 3 indices 0 1 parent matrix, matrix [ 0 ] [ 1 ]
// CHECK-NEXT: deep: VarSelect top.cube[1][0][3] = 103 indices 1 0 3 parent cube, cube [ 1 ] [ 0 ] [ 3 ]
// CHECK-NEXT: dynamic_: VarSelect top.matrix[1][2] = 12 indices 1 2 parent matrix, matrix [ row ] [ row + 1 ]
// CHECK-NEXT: outside: VarSelect top.matrix[1][3] = 0 indices 1 3 parent matrix, matrix [ row ] [ row + 2 ]
// CHECK-NEXT: repeated: VarSelect top.cube[1][0][1] = 101 indices 1 0 1 parent cube, cube [ row ] [ 0 ] [ row ]
// CHECK-NEXT: member: IntVar top.state.count = 5 indices parent state, state.count same
// CHECK-NEXT: sum: Operation = 8, state.count + matrix [ 0 ] [ 1 ]
// CHECK-NEXT: ref_element: VarSelect top.matrix[1][0] = 10 indices 1 0 parent matrix, matrix [ 1 ] [ 0 ]
// CHECK-NEXT: ref_member: IntVar top.state.count = 5 indices parent state, state.count same
// CHECK: dynamic_: VarSelect top.matrix[0][1] = 3 indices 0 1 parent matrix
// CHECK-NEXT: outside: VarSelect top.matrix[0][2] = 0 indices 0 2 parent matrix
