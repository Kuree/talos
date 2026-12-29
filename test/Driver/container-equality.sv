// RUN: %split-file %s %t
// RUN: talos -O0 %t/test.sv -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 %t/test.sv -o %t/o3 && %t/o3 | FileCheck %s
// RUN: talos -O3 --two-state %t/bits.sv -o %t/two && %t/two | FileCheck %s --check-prefix=BITS
// RUN: talos --execution-tier=bytecode %t/test.sv -o %t/bc && %t/bc | FileCheck %s
// RUN: talos -O0 -emit-sim %t/bits.sv -o - | FileCheck %s --check-prefix=SIM

// The equality of dynamic arrays and queues, also nested ones, is the
// conjunction of the equalities of their elements (IEEE 1800-2023 7.10,
// 11.4.5): a known difference gives 0, otherwise an x or z bit gives x. The
// case equality also compares the x and z bits.

// CHECK: random 0 mismatches
// CHECK-NEXT: x 0 1 0
// CHECK-NEXT: empty 1 0
// CHECK-NEXT: values 1 0
// CHECK-NEXT: wait 30
// BITS: random 0 mismatches
// One operation compares the rows, without a loop over the elements.
// SIM: simulation.container.equal

//--- test.sv
`define COMPARE(NAME, T) \
  class NAME; \
    typedef T row_t[$]; \
    static function logic same(row_t a, row_t b); \
      logic r = a.size() == b.size(); \
      if (r) foreach (a[i]) r &= a[i] == b[i]; \
      return r; \
    endfunction \
    static function int run(int seed); \
      row_t a, b, rows[$], other[$]; \
      logic all; \
      int bad = 0; \
      void'($urandom(seed)); \
      for (int n = 0; n < 200; n++) begin \
        int size = $urandom_range(0, n % 20 == 0 ? 700 : 9); \
        a.delete(); b.delete(); \
        repeat ($urandom_range(0, 12)) begin \
          b.push_back(0); void'(b.pop_front()); \
        end \
        for (int i = 0; i < size; i++) begin \
          T v = T'({$urandom, $urandom, $urandom}); \
          if ($urandom_range(0, 9) == 0) v[2] = 1'bx; \
          a.push_back(v); \
          if ($urandom_range(0, 30) == 0) v[$urandom_range(0, $bits(T) - 1)] ^= 1; \
          b.push_back(v); \
        end \
        if ($urandom_range(0, 9) == 0) b.push_back(0); \
        if ((a == b) !== same(a, b)) bad++; \
        if ((a != b) !== !same(a, b)) bad++; \
        if ((a === b) !== (a.size() == b.size() && 0 == diff(a, b))) bad++; \
        rows.push_back(a); other.push_back(b); \
        if (rows.size() > 3) begin \
          void'(rows.pop_front()); void'(other.pop_front()); \
        end \
        all = 1; \
        foreach (rows[i]) all &= same(rows[i], other[i]); \
        if ((rows == other) !== all) bad++; \
      end \
      return bad; \
    endfunction \
    static function int diff(row_t a, row_t b); \
      diff = 0; \
      foreach (a[i]) if (a[i] !== b[i]) diff++; \
    endfunction \
  endclass

typedef struct packed { logic [2:0] a; bit [9:0] b; } pair_t;
typedef bit [6:0] narrow_t;
typedef bit [31:0] word_t;
typedef bit [99:0] wide_t;
typedef logic [12:0] logic_t;
typedef logic [79:0] wide_logic_t;
`COMPARE(narrow, narrow_t)
`COMPARE(word, word_t)
`COMPARE(wide, wide_t)
`COMPARE(four, logic_t)
`COMPARE(wide_four, wide_logic_t)
`COMPARE(pair, pair_t)

module test;
  int rows[$][$], g[$][$];
  int fixed[], other[];
  logic [3:0] p[$], q[$];
  int bound[$:5], limit[$:5];
  initial begin
    $display("random %0d mismatches", narrow::run(1) + word::run(2) +
             wide::run(3) + four::run(4) + wide_four::run(5) + pair::run(6));
    p = '{4'b1x01, 4'b0000};
    q = '{4'b1x01, 4'b0001};
    $write("x %b ", p == q);
    q[1] = 0;
    $display("%b %b", p === q, (p == q) !== 1'bx);
    $display("empty %b %b", fixed == other, rows != g);
    fixed = '{1, 2, 3};
    other = '{1, 2, 3};
    bound = '{1, 2, 3, 4};
    limit = '{1, 2, 3, 5};
    $display("values %b %b", fixed == other, bound == limit);
    rows = '{'{1, 2}, '{3}};
    g = '{'{1, 2}, '{4}};
    wait (rows == g);
    $display("wait %0t", $time);
  end
  initial begin
    #10 rows[1].push_back(4);
    #10 rows[1][0] = 4;
    #10 void'(rows[1].pop_back());
  end
endmodule

//--- bits.sv
typedef bit [6:0] row_t[$];
module bits;
  row_t a, b;
  int bad;
  initial begin
    for (int n = 0; n < 300; n++) begin
      automatic bit same = 1;
      if (n % 3) a.push_back(7'(n)); else a.push_front(7'(n));
      if (n % 3) b.push_back(7'(n)); else b.push_front(7'(n + (n == 200)));
      foreach (a[i]) same &= a[i] == b[i];
      if ((a == b) != same) bad++;
      if (n == 250) foreach (b[i]) b[i] = a[i];
    end
    $display("random %0d mismatches", bad);
  end
endmodule
