// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// Partial writes below a container or element read keep the whole container
// or element as an input and suppress the block's own writes (IEEE 1800-2023
// 9.2.2.2.1, 11.5.3).
module top;
  typedef struct { int a, b; } pair_t;
  typedef struct packed { bit [63:0] hi; bit [7:0] lo; } pstruct_t;
  typedef union packed { bit [15:0] bits; logic [15:0] raw; } punion_t;
  typedef int row_t[$];

  bit [7:0] q8_dyn[$] = '{0, 0};
  bit [7:0] q8_whole[$] = '{0, 0};
  bit [7:0] q8_latch[$] = '{0, 0};
  bit [7:0] m8[int] = '{0: 0, 1: 0};
  bit [7:0] empty_m[int];
  bit [7:0] empty_disjoint[int];
  logic [129:0] wide_d[] = '{130'd0, 130'd0};
  pair_t qpair[$] = '{'{0, 0}};
  pstruct_t qps[$] = '{72'd0};
  punion_t qpu[$] = '{16'd0};
  row_t nested[$] = '{'{0, 0}, '{0, 0}};
  row_t nested_elem[$] = '{'{0, 0}, '{0, 0}};

  int i = 0;
  bit en = 0;
  bit out_q, out_m, out_empty;
  bit [7:0] out_whole8, out_latch8, out_disjoint;
  logic [129:0] out_wide;
  pair_t out_pair;
  pstruct_t out_ps;
  punion_t out_pu;
  int out_nested, out_nested_elem;
  int runs[8];

  // Dynamic index read with partial bit write (blocking + active self-write).
  always_comb begin
    out_q = q8_dyn[i][1];
    if (en && runs[0] < 10) q8_dyn[0][0] = ~q8_dyn[0][0];
    runs[0]++;
  end
  always_comb begin
    out_m = m8[i][1];
    if (en && runs[1] < 10) m8[0][0] = ~m8[0][0];
    runs[1]++;
  end
  // Empty associative array allocated on the block's own first partial write.
  always_comb begin
    out_empty = empty_m[i][1];
    if (en && runs[2] < 10) empty_m[0][0] = 1;
    runs[2]++;
  end
  // Empty associative array with disjoint written and read keys.
  always_comb begin
    if (en && runs[7] < 10) empty_disjoint[1] = 8'd5;
    out_disjoint = empty_disjoint[0];
    runs[7]++;
  end
  // Whole element read with partial bit/member writes across types.
  always_comb begin
    if (en && runs[3] < 10) q8_whole[0][0] = ~q8_whole[0][0];
    out_whole8 = q8_whole[0];
    runs[3]++;
  end
  always_latch begin
    if (en && runs[4] < 10) q8_latch[0][0] = 1;
    out_latch8 = q8_latch[0];
    runs[4]++;
  end
  always_comb begin
    if (en) qpair[0].a = 1;
    out_pair = qpair[0];
  end
  always_comb begin
    if (en) wide_d[0][0] = 1'b1;
    out_wide = wide_d[0];
  end
  always_comb begin
    if (en) qps[0].lo[0] = 1'b1;
    out_ps = qps[0];
  end
  always_comb begin
    if (en) qpu[0].bits[0] = 1'b1;
    out_pu = qpu[0];
  end
  // Nested containers: dynamic outer index and fixed outer index.
  always_comb begin
    out_nested = nested[i][1];
    if (en && runs[5] < 10) nested[0][0] = runs[5];
    runs[5]++;
  end
  always_comb begin
    out_nested_elem = nested_elem[0][i];
    if (en && runs[6] < 10) nested_elem[0][1] = runs[6];
    runs[6]++;
  end

  task automatic drive_siblings();
    q8_dyn[0][1] = 1;
    q8_whole[0][7] = 1;
    q8_latch[0][7] = 1;
    m8[0][1] = 1;
    empty_m[0][1] = 1;
    empty_disjoint[0] = 8'd42;
    qpair[0].b = 7;
    wide_d[0][129] = 1'b1;
    qps[0].hi[63] = 1'b1;
    qpu[0].raw[15] = 1'b1;
    nested[0][1] = 5;
    nested_elem[0][0] = 9;
  endtask

  initial begin
    #1 $display("init %b %b %b %0d %0d %0d %0d %0d %b %b %b %0d %0d",
                out_q, out_m, out_empty, out_disjoint, out_whole8, out_latch8,
                out_pair.a, out_pair.b, out_wide[129], out_ps.hi[63],
                out_pu.raw[15], out_nested, out_nested_elem);
    drive_siblings();
    #1 $display("sib %b %b %b %0d %0d %0d %0d %0d %b %b %b %0d %0d",
                out_q, out_m, out_empty, out_disjoint, out_whole8, out_latch8,
                out_pair.a, out_pair.b, out_wide[129], out_ps.hi[63],
                out_pu.raw[15], out_nested, out_nested_elem);
    // Enable own writes: none of the blocks may enter a self-wake loop.
    en = 1;
    #1 $display("self %0d %0d %0d %0d %0d %0d %0d %0d",
                runs[0] < 10, runs[1] < 10, runs[2] < 10, runs[3] < 10,
                runs[4] < 10, runs[5] < 10, runs[6] < 10, runs[7] < 10);
    $finish(0);
  end
endmodule
// CHECK: init 0 0 0 0 0 0 0 0 0 0 0 0 0
// CHECK-NEXT: sib 1 1 1 42 128 128 0 7 1 1 1 5 9
// CHECK-NEXT: self 1 1 1 1 1 1 1 1
