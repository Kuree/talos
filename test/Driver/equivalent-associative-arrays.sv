// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Associative arrays with equivalent element types are equivalent (6.22.2):
// they can be assigned to each other (7.9.9) and be elements of assignment
// compatible arrays (7.6) in every nesting. The copy has the keys, the values
// and the default (7.9.11), and does not change with the source.
module top;
  typedef bit [7:0] A[string];
  typedef bit [1:0][3:0] B[string];
  A a, queue[$], from[2];
  B b, fixed[2], dynamic[], other[$], swapped[1:0];
  typedef logic [129:0] W[int][$];
  typedef logic [1:0][64:0] V[int][$];
  W wide[];
  V copied[1];
  function automatic bit [7:0] get(B x, string key);
    return x[key];
  endfunction
  initial begin
    a = '{"k": 8'h12, "m": 8'h34, default: 8'hee};
    b = a;
    queue = '{a, a};
    queue[1]["k"] = 8'h56;
    fixed = queue;
    dynamic = queue;
    a["k"] = 0;
    a["n"] = 1;
    queue[1].delete();
    // CHECK: 12 34 2 ee
    $display("%h %h %0d %h", b["k"], b["m"], b.num(), b["none"]);
    // CHECK-NEXT: 12 56 34 2 ee
    $display("%h %h %h %0d %h", fixed[0]["k"], fixed[1]["k"], fixed[1]["m"],
             fixed[1].num(), fixed[1]["none"]);
    // CHECK-NEXT: 56 ee, 01
    $display("%h %h, %h", dynamic[1]["k"], dynamic[1]["none"], get(a, "n"));
    // The left element is the first one, whatever its index is.
    from = dynamic;
    other = from;
    swapped = from;
    from[1]["k"] = 0;
    // CHECK-NEXT: 56 2, 12 56 ee
    $display("%h %0d, %h %h %h", other[1]["k"], other[1].num(),
             swapped[1]["k"], swapped[0]["k"], swapped[0]["none"]);
    // Four-state elements of more than 128 bits, in queues in the arrays.
    wide = new[1];
    wide[0][-4] = '{130'd3, {1'bz, 128'd5, 1'bx}};
    copied = wide;
    wide[0][-4][1] = 0;
    // CHECK-NEXT: z x 5, 3 2 1
    $display("%b %b %0d, %0d %0d %0d", copied[0][-4][1][1][64],
             copied[0][-4][1][0][0], copied[0][-4][1][0][3:1],
             copied[0][-4][0][0], copied[0][-4].size(), copied[0].num());
  end
endmodule
