// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2, 11.4.5: assigning the same NaN to a real or
// shortreal container element, or directly to a real member of an element,
// wakes real observers and @* / always_comb, while preserving the sign bit of
// zero for bit observers and keeping equal finite values silent. Whole-struct
// assignments compare by bytes. The whole queue changes representation twice
// for signed zero. The static prefix q[0] has real equality, so its four NaN
// events and one finite event give 41.
module top;
  typedef struct { real v; int id; } rec_t;
  real q[$] = {0.0};
  real d[] = '{0.0};
  real a[int] = '{0: 0.0};
  shortreal sq[$] = {0.0};
  rec_t rq[$] = '{'{1.0, 5}};
  real qnan = $bitstoreal(64'h7ff8000000000001);
  real nzero = $bitstoreal(64'h8000000000000000);
  shortreal sqnan = $bitstoshortreal(32'h7fc00001);
  rec_t rtmp;

  int q_real, q_bits, q_star, q_comb;
  int d_real, d_bits, a_real, a_bits, sq_real, sq_bits;
  int r_real, r_bits, r_star;

  always @(q[0]) q_real++;
  always @($realtobits(q[0])) q_bits++;
  always @* if ($time) q_star += (q[0] == q[0]) ? 1 : 10;
  always_comb if ($time) q_comb += (q[0] == q[0]) ? 1 : 10;
  always @(d[0]) d_real++;
  always @($realtobits(d[0])) d_bits++;
  always @(a[0]) a_real++;
  always @($realtobits(a[0])) a_bits++;
  always @(sq[0]) sq_real++;
  always @($shortrealtobits(sq[0])) sq_bits++;
  always @(rq[0].v) r_real++;
  always @($realtobits(rq[0].v)) r_bits++;
  always @* if ($time) r_star += (rq[0].id > 0) ? 1 : 0;

  initial begin
    // Signed zero changes bits but not numeric real equality.
    #1 q = {nzero};
    #1 q = q;
    #1 q = {0.0};
    // Repeated NaN wakes real observers (including self-assign and element write).
    #1 q = {qnan}; d = '{qnan}; a = '{0: qnan}; sq = {sqnan};
    #1 q = {qnan}; d = '{qnan}; a = '{0: qnan}; sq = {sqnan};
    #1 q = q;
    #1 q[0] = qnan;
    #1 q = {1.0}; d = '{1.0}; a = '{0: 1.0}; sq = {1.0};
    #1 q = {1.0};

    // Struct with real leaf: equal finite stays silent, signed zero wakes bits,
    // whole-struct NaN compares by bytes, direct real member write wakes.
    #1 rq = '{'{1.0, 5}};
    #1 rtmp.v = nzero; rtmp.id = 5; rq = {rtmp};
    #1 rtmp.v = 0.0; rq = {rtmp};
    #1 rtmp.v = qnan; rtmp.id = 5; rq = {rtmp};
    #1 rq = {rtmp};
    #1 rq = rq;
    #1 rq[0].v = qnan;
    #1 rtmp.v = 2.0; rq = {rtmp};
    #1 $display("q=%0d/%0d/%0d/%0d da=%0d/%0d aa=%0d/%0d sq=%0d/%0d rq=%0d/%0d/%0d",
                q_real, q_bits, q_star, q_comb,
                d_real, d_bits, a_real, a_bits, sq_real, sq_bits,
                r_real, r_bits, r_star);
    $finish;
  end
endmodule

// CHECK: q=5/4/43/41 da=3/2 aa=3/2 sq=3/2 rq=4/4/5
