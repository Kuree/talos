// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A signed operand of an unsigned expression is extended with zeros, in a
// constraint as elsewhere (IEEE 1800-2023 11.8.2). An assignment, an argument
// and a cast extend by the sign of their source (11.8.3).
module top;
  class Values;
    rand bit [16:0] x;
    shortint s = -1, q[$] = '{-1}, f[1] = '{-1};
    logic signed [7:0] w = -2;
    bit choose = 1;
    function automatic bit [31:0] widen(shortint value);
      return value;
    endfunction
    function automatic bit same(bit [16:0] left, shortint right);
      return left == right;
    endfunction
  endclass
  Values v = new;
  int unsigned u;

  bit signed [2:0] narrow;
  bit [5:0] wide;
  covergroup equal;
    option.cross_retain_auto_bins = 0;
    x: coverpoint narrow { bins each[] = {[-4:3]}; }
    y: coverpoint wide { bins each[] = {[0:63]}; }
    both: cross x, y { bins same = both with (y == x); }
  endgroup
  equal cover_5 = new, cover_61 = new;

  initial begin
    // CHECK: element 65535 65535
    void'(v.randomize() with { x == q[0]; });
    $write("element %0d", v.x);
    void'(v.randomize() with { x == f[0]; });
    $display(" %0d", v.x);
    // CHECK: operator 254 65280 1 65535
    void'(v.randomize() with { x == w; });
    $write("operator %0d", v.x);
    void'(v.randomize() with { x == (s ^ 16'd255); });
    $write(" %0d", v.x);
    void'(v.randomize() with { x == -s + 17'h10000; });
    $write(" %0d", v.x);
    void'(v.randomize() with { x == (choose ? s : 17'd4); });
    $display(" %0d", v.x);
    // CHECK: bound 65535
    void'(v.randomize() with { x >= s; x < 17'h10000; });
    $display("bound %0d", v.x);
    // CHECK: function 65535 1
    void'(v.randomize() with { same(x, s); });
    $write("function %0d", v.x);
    $display(" %0d", v.randomize() with { widen(s) == 32'hffff_ffff; });
    // CHECK: cast 131071 131071
    void'(v.randomize() with { x == 17'(s); });
    $write("cast %0d", v.x);
    void'(v.randomize() with { x == unsigned'(17'(s)); });
    $display(" %0d", v.x);
    // CHECK: dist 65535
    void'(v.randomize() with { x dist {s := 1}; });
    $display("dist %0d", v.x);
    // An element of a concatenation keeps its width (11.4.12).
    // CHECK: concatenation fefe
    void'(v.randomize() with { x == {w, w}; });
    $display("concatenation %h", v.x[15:0]);
    // A cross bin: -3 has the bits of 5.
    // CHECK: cross 100 0
    narrow = -3;
    wide = 5;
    cover_5.sample();
    wide = 61;
    cover_61.sample();
    $display("cross %0.0f %0.0f", cover_5.both.get_inst_coverage(),
             cover_61.both.get_inst_coverage());
    // The operand of an operator with one operand and of a shift too.
    // CHECK: procedural ffff0001 0001fffe
    u = -v.s + 32'd0;
    $write("procedural %h", u);
    u = (v.s << 1) + 32'd0;
    $display(" %h", u);
  end
endmodule
