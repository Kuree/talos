// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0 && not --status=19 %t/o0 2> %t/errors | FileCheck %s
// RUN: FileCheck %s --check-prefix=ERROR --implicit-check-not=error: < %t/errors
// RUN: talos --execution-tier=native -O3 %s -o %t/o3 && not --status=19 %t/o3 2> %t/errors.o3 | FileCheck %s
// RUN: diff %t/errors %t/errors.o3
// RUN: talos --execution-tier=bytecode -O1 %s -o %t/bytecode && not --status=19 %t/bytecode 2> %t/errors.bytecode | FileCheck %s
// RUN: diff %t/errors %t/errors.bytecode

// The operands of the constraints of a class are read when randomize() makes
// them (IEEE 1800-2023 18.3, 18.5.12). One of an inactive block or behind a
// state guard is not. A random variable whose rand_mode is off is a state
// variable (18.8). Its x and z bits count where the constraint reads them,
// also through a function, a selection or an index.
module top;
  // One member of a state condition that does not decide it is an error.
  class Guards;
    bit flag;
    logic [3:0] s = 4'b1xz1;
    rand bit x;
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+4]]:24: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+4]]:24: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+4]]:24: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+4]]:24: error: constraint state contains X or Z
    constraint both  { if ((s != 0) && !flag) x == 1; else x == 0; }
    constraint any   { (flag || (s != 0)) -> x == 1; }
    constraint both2 { if ((s != 0) && flag) x == 1; else x == 0; }
    constraint any2  { (!flag || (s != 0)) -> x == 1; }
  endclass

  // A frozen variable, read in part.
  class Frozen;
    rand logic [7:0] v, a[3];
    rand bit [3:0] x;
    int i = 1;
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+3]]:21: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+3]]:21: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+3]]:21: error: constraint state contains X or Z
    constraint c0 { x == v[7:4]; }
    constraint c1 { x == a[i][7:4]; }
    constraint c2 { x[0] == v[4]; }
    constraint c3 { x == v[3:0]; }
    constraint c4 { x == a[1][3:0]; }
    constraint c5 { x[0] == v[3]; }
  endclass

  function automatic logic [3:0] mix(bit [3:0] a, logic [3:0] m);
    return a ^ m;
  endfunction

  // The function runs after its argument was chosen (18.5.11).
  class Calls;
    rand bit [3:0] a, b;
    logic [3:0] m = 4'b1xz1;
    constraint range { a inside {[1:3]}; }
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+1]]:24: error: constraint state contains X or Z
    constraint mixed { b == mix(a, m); }
  endclass

  // Elements and sizes of dynamic arrays.
  class Rows;
    logic [3:0] s[] = '{3, 4'b1xz1, 2}, q[$] = '{7, 4'bz, 2};
    rand bit [3:0] x[];
    rand bit [3:0] y;
    bit all;
    constraint size { x.size() == s.size(); x.size() <= 3; }
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+2]]:{{[0-9]+}}: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+2]]:{{[0-9]+}}: error: constraint state contains X or Z
    constraint each { foreach (x[i]) if (i == 0 || all) x[i] == s[i]; }
    constraint set { y inside {q}; }
  endclass

  // The weights and members of other constraints. A soft constraint is
  // an error like a hard one.
  class Others;
    rand logic [3:0] a, b;
    rand bit [3:0] x;
    logic [3:0] s = 4'b0x10;
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+3]]:{{[0-9]+}}: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+3]]:{{[0-9]+}}: error: constraint state contains X or Z
    // ERROR-DAG: randomize-class-symbols.sv:[[@LINE+3]]:{{[0-9]+}}: error: constraint state contains X or Z
    constraint c0 { unique {a, b}; }
    constraint c1 { x dist {1 := s, 2 := 1}; }
    constraint c2 { soft x == s; }
  endclass

  Guards guards = new;
  Frozen frozen = new;
  Calls calls = new;
  Rows rows = new;
  Others others = new;
  initial begin
    for (int k = 0; k < 4; k++) begin
      guards.flag = k[0];
      for (int c = 0; c < 4; c++) begin
        guards.constraint_mode(0);
        case (c)
          0: guards.both.constraint_mode(1);
          1: guards.any.constraint_mode(1);
          2: guards.both2.constraint_mode(1);
          3: guards.any2.constraint_mode(1);
        endcase
        $write("%0d", guards.randomize());
      end
      $write(" ");
    end
    // CHECK: 0011 1100 0011 1100
    $display;

    frozen.v = 'bxxzz1001;
    frozen.a[1] = 'bxxzz1001;
    for (int k = 0; k < 3; k++) begin
      frozen.v.rand_mode(k == 1);
      frozen.a[1].rand_mode(k == 1);
      if (k == 2) begin
        frozen.v = 8'h19;
        frozen.a[1] = 8'h19;
      end
      for (int c = 0; c < 6; c++) begin
        frozen.constraint_mode(0);
        case (c)
          0: frozen.c0.constraint_mode(1);
          1: frozen.c1.constraint_mode(1);
          2: frozen.c2.constraint_mode(1);
          3: frozen.c3.constraint_mode(1);
          4: frozen.c4.constraint_mode(1);
          5: frozen.c5.constraint_mode(1);
        endcase
        $write("%0d", frozen.randomize());
      end
      $write(" ");
    end
    // CHECK: 000111 111111 111111
    $display;

    $write("%0d", calls.randomize());
    calls.mixed.constraint_mode(0);
    $write("%0d", calls.randomize());
    calls.mixed.constraint_mode(1);
    calls.m = 5;
    // CHECK: 0111
    $write("%0d", calls.randomize());
    $display("%0d", calls.b == (calls.a ^ 5));

    rows.set.constraint_mode(0);
    $write("%0d", rows.randomize());
    $write("%0d", rows.x[0] == 3);
    rows.all = 1;
    $write("%0d", rows.randomize());
    rows.s[1] = 6;
    $write("%0d", rows.randomize());
    $write("%0d", rows.x[1] == 6);
    rows.set.constraint_mode(1);
    $write("%0d", rows.randomize());
    rows.q[1] = 5;
    $write("%0d", rows.randomize());
    // CHECK: 11011011
    $display("%0d", rows.y inside {7, 5, 2});

    others.b = 4'bx1;
    others.b.rand_mode(0);
    for (int k = 0; k < 2; k++) begin
      for (int c = 0; c < 3; c++) begin
        others.constraint_mode(0);
        case (c)
          0: others.c0.constraint_mode(1);
          1: others.c1.constraint_mode(1);
          2: others.c2.constraint_mode(1);
        endcase
        $write("%0d", others.randomize());
      end
      $write(" ");
      others.b = 2;
      others.s = 2;
    end
    // CHECK: 000 111
    $display;
  end
endmodule
