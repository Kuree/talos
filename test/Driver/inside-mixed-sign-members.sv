// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// The left operand of an inside operator and all items of the set, down to the
// elements of its arrays, have one common type, as the expressions of a case
// statement do (IEEE 1800-2023 11.4.13, 11.8.1, 11.8.2, 12.5): the width of the
// widest one, and signed only if all are signed.
module top;
  byte s = -3;
  byte unsigned x = 8'hfd, y = 8'h02;
  byte q[$] = '{-3, 5}, f[2] = '{-3, 5}, d[] = '{-3}, a[int] = '{7: -3};
  byte unsigned uq[$] = '{8'hfd};
  bit signed [2:0] narrow[$] = '{-3};
  int wide[$] = '{-3}, wf[1] = '{253};
  int n = -3, calls;

  localparam byte P = -3;
  localparam byte unsigned X = 8'hfd, Y = 8'h02;
  localparam byte F[2] = '{-3, 5};
  localparam int N = -3;
  localparam bit [0:9] L = {
      P inside {-3, 32'd9}, P inside {[-5:0], 8'd9}, (P + 1) inside {-2, 32'd9},
      X inside {~Y}, X inside {~Y, 9}, (X + 8'd3) inside {8'd0},
      (X + 8'd3) inside {8'd0, 16'd300}, N inside {F},
      N inside {F, 32'd9}, 253 inside {F, 32'd9}};

  function automatic bit all_signed(byte value);
    case (value) inside
      [-5:-4]: return 1;
      -3, 9: return 1;
      default: return 0;
    endcase
  endfunction
  // The unsigned item of the last branch makes all operands unsigned.
  function automatic bit one_unsigned(byte value);
    case (value) inside
      [-5:-4]: return 1;
      -3: return 1;
      32'd9: return 1;
      default: return 0;
    endcase
  endfunction
  function automatic byte next();
    ++calls;
    return -3;
  endfunction

  class Results;
    rand bit [0:15] r;
    byte q[$] = '{-3, 5}, f[2] = '{-3, 5};
    byte unsigned uf[1] = '{8'hfd};
  endclass
  Results o = new;

`define CASE(value, set) \
  case (value) inside set: $write("1"); default: $write("0"); endcase

  initial begin
    // CHECK: run time 0 0 0 10 10
    $display("run time %b %b %b %b%b %b%b", s inside {-3, 32'd9},
             s inside {[-5:0], 8'd9}, (s + 1) inside {-2, 32'd9},
             x inside {~y}, x inside {~y, 9}, (x + 8'd3) inside {8'd0},
             (x + 8'd3) inside {8'd0, 16'd300});
    // CHECK-NEXT: constant 0001010101
    $display("constant %b", L);
    // CHECK-NEXT: case 0001010
    $write("case ");
    case (s) inside -3, 32'd9: $write("1"); default: $write("0"); endcase
    case (s) inside [-5:0], 8'd9: $write("1"); default: $write("0"); endcase
    case (s + 1) inside -2, 32'd9: $write("1"); default: $write("0"); endcase
    `CASE(x, ~y)
    case (x) inside ~y, 9: $write("1"); default: $write("0"); endcase
    `CASE(x + 8'd3, 8'd0)
    case (x + 8'd3) inside 8'd0: $write("1"); 16'd300: $write("1");
      default: $write("0"); endcase
    // CHECK-NEXT: branches 1 0
    $display("\nbranches %b %b", all_signed(s), one_unsigned(s));

    // The operands are the same in a constraint.
    // CHECK-NEXT: constraint 1 0001010 1010 10
    $write("constraint %0d", o.randomize() with {
      r[0] == (s inside {-3, 32'd9});
      r[1] == (s inside {[-5:0], 8'd9});
      r[2] == ((s + 1) inside {-2, 32'd9});
      r[3] == (x inside {~y});
      r[4] == (x inside {~y, 9});
      r[5] == ((x + 8'd3) inside {8'd0});
      r[6] == ((x + 8'd3) inside {8'd0, 16'd300});
      r[7] == (n inside {q});
      r[8] == (n inside {q, 32'd9});
      r[9] == (n inside {f});
      r[10] == (n inside {f, 32'd9});
      r[11] == all_signed(s);
      r[12] == one_unsigned(s);
      r[13] == (s inside {uf});
      r[14] == (n inside {uf});
      r[15] == 0;
    });
    $display(" %b %b %b", o.r[0:6], o.r[7:10], o.r[11:12]);
    // CHECK-NEXT: unsigned element 10
    $display("unsigned element %b", o.r[13:14]);

    // Signed elements extend their sign only if all operands are signed.
    // CHECK-NEXT: arrays 1111 0000 1
    $write("arrays %b%b%b%b", n inside {q}, n inside {f}, n inside {d},
           n inside {a});
    $write(" %b%b%b%b", n inside {q, 32'd9}, n inside {f, 32'd9},
           n inside {d, 32'd9}, n inside {a, 32'd9});
    $display(" %b", n inside {narrow, wide});
    // An element of a wider or an unsigned array changes the others.
    // CHECK-NEXT: other elements 1 0 1 0 1
    $display("other elements %b %b %b %b %b", s inside {wide}, s inside {wf},
             s inside {uq}, n inside {uq}, 253 inside {q, uq});
    // CHECK-NEXT: case arrays 1100 01
    $write("case arrays ");
    `CASE(n, q)
    `CASE(n, f)
    case (n) inside q: $write("1"); 32'd9: $write("1"); default: $write("0");
    endcase
    case (n) inside f, 32'd9: $write("1"); default: $write("0"); endcase
    $write(" ");
    `CASE(n, uq)
    case (253) inside q, uq: $display("1"); default: $display("0"); endcase

    // The left operand is evaluated once.
    // CHECK-NEXT: once 1 1
    n = next() inside {q, 8'd9, [8'd1:8'd2]};
    $display("once %0d %0d", n, calls);
  end
endmodule
