// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// The elements of an array in the set of an inside operator or a case-inside
// statement are its members, down to a singular value (IEEE 1800-2023 11.4.13,
// 12.5.4). The bits of an array as a whole are not.
module top;
  typedef logic [69:0] wide_t;
  byte q[$] = '{5, 6}, empty[$], d[] = '{5}, a[string] = '{"one": 7};
  byte negative[$] = '{-3};
  byte pairs[$][2] = '{'{1, 2}, '{3, 4}}, queues[2][$] = '{'{1}, '{8, 9}};
  byte rows[][];
  int n[2][2] = '{'{1, 2}, '{3, 4}};
  wide_t wq[$] = '{70'h20_0000_0000_0000_0001, 3};
  wide_t wf[2] = '{70'h20_0000_0000_0000_0001, 3}, w;
  bit [63:0] longs[$] = '{64'h8000_0000_0000_0005};
  logic [3:0] unknown[$] = '{4'b1x0x, 4'b0011}, x;
  string names[$] = '{"ab", "cd"}, s;
  real reals[$] = '{1.5, 2.5}, r;
  shortint k;
  int i;

  class Values;
    rand bit [4:0] v;
    byte q[$] = '{5, 6}, d[] = '{7}, f[2] = '{8, 9}, empty[$];
    wide_t wq[$] = '{70'h20_0000_0000_0000_0001};
    function bit holds(int value);
      case (value) inside
        q, d: return 1;
        f: return 1;
        empty: return 1;
        default: return 0;
      endcase
    endfunction
    function bit wide(bit [69:0] value);
      case (value) inside
        wq: return 1;
        default: return 0;
      endcase
    endfunction
  endclass
  Values o = new;

  // Each pair is the result of the statement and of the operator.
`define SHOW(value, set) \
  case (value) inside set: $write(" 1"); default: $write(" 0"); endcase \
  $write("%b", (value) inside {set});

  initial begin
    // CHECK: queue 00 11 00
    $write("queue");
    k = 16'h0506;
    `SHOW(k, q)
    k = 5;
    `SHOW(k, q)
    `SHOW(k, empty)
    // CHECK-NEXT: dynamic 11 00 associative 00 11
    $write("\ndynamic");
    `SHOW(k, d)
    k = 7;
    `SHOW(k, d)
    $write(" associative");
    k = 1;
    `SHOW(k, a)
    k = 7;
    `SHOW(k, a)
    // CHECK-NEXT: signed 11 00
    $write("\nsigned");
    k = -3;
    `SHOW(k, negative)
    k = 253;
    `SHOW(k, negative)
    // CHECK-NEXT: nested 11 11 11 00 00 00 00 11
    $write("\nnested");
    rows = new[2];
    rows[0] = '{1};
    rows[1] = '{2, 3};
    i = 3;
    `SHOW(i, n)
    `SHOW(i, rows)
    `SHOW(i, pairs)
    `SHOW(i, queues)
    i = 9;
    `SHOW(i, n)
    `SHOW(i, rows)
    `SHOW(i, pairs)
    `SHOW(i, queues)
    // CHECK-NEXT: wide 11 11 00 00 11 00
    $write("\nwide");
    w = 70'h20_0000_0000_0000_0001;
    `SHOW(w, wq)
    `SHOW(w, wf)
    w = 1;
    `SHOW(w, wq)
    `SHOW(w, wf)
    w = 64'h8000_0000_0000_0005;
    `SHOW(w, longs)
    w = 5;
    `SHOW(w, longs)
    // CHECK-NEXT: unknown 11 0x 00
    $write("\nunknown");
    x = 4'b1101;
    `SHOW(x, unknown)
    x = 4'b0x11;
    `SHOW(x, unknown)
    x = 4'b0010;
    `SHOW(x, unknown)
    // CHECK-NEXT: string 11 00 real 11 00
    $write("\nstring");
    s = "cd";
    `SHOW(s, names)
    s = "abcd";
    `SHOW(s, names)
    $write(" real");
    r = 2.5;
    `SHOW(r, reals)
    r = 2.0;
    `SHOW(r, reals)
    // CHECK-NEXT: constraint 1 1 0 1 0
    $display("\nconstraint %0d %0d %0d %0d %0d",
             o.randomize() with { holds(v); v == 6; },
             o.randomize() with { holds(v); v == 9; },
             o.randomize() with { holds(v); v == 10; },
             o.randomize() with { wide({65'h1_0000_0000_0000_0000, v}); v == 1; },
             o.randomize() with { wide({65'h0, v}); v == 1; });
  end
endmodule
