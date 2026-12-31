// RUN: talos -O0 %s -o %t.o0 && %t.o0 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vr && %t.vr --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vf && %t.vf --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk --converge-limit=12000 | FileCheck %s

// IEEE 1800-2023 4.7, 7.10, 9.2.2.3, 9.4.2, 9.4.2.2: general Active re-arm
// interleaving settles always_latch, always @*, dynamic arrays (including
// real NaN payloads and signed zero), conditional repeated writes, whole
// container literals with defaults, and unpacked array/struct/union elements.
module top;
  typedef logic [159:0] wide_t;
  typedef wide_t uarr_t[2];
  typedef struct { bit [63:0] tag; logic [95:0] mid; wide_t data; } ustruct_t;
  typedef union { wide_t data; wide_t other; } uunion_t;

  // 1. Mixed always_comb / always_latch / always @* ring.
  bit [7:0] ra[$] = {0}, rb[$] = {0}, rc[$] = {0};
  bit [7:0] rp, rq, rr;
  bit en;
  always_comb begin ra[0] = 2; if (en) ra[0] = 11; rp = rc[0]; end
  always_latch begin rb[0] = 4; if (en) rb[0] = 13; rq = ra[0]; end
  always @* begin rc[0] = 6; if (en) rc[0] = 15; rr = rb[0]; end

  // 2. Dynamic arrays of real (f64) and shortreal (f32) with NaN payloads and -0.0.
  real da[] = {0.0}, db[] = {0.0}, dsample;
  shortreal sa[] = {0.0}, sb[] = {0.0}, ssample;
  int mode;
  always_comb begin
    da[0] = $bitstoreal(64'h3ff0_0000_0000_0000);
    sa[0] = $bitstoshortreal(32'h3f80_0000);
    if (mode == 1) begin
      da[0] = $bitstoreal(64'h7ff8_0000_0000_0001);
      sa[0] = $bitstoshortreal(32'h7fc0_0001);
    end else if (mode == 2) begin
      da[0] = $bitstoreal(64'h8000_0000_0000_0000);
      sa[0] = $bitstoshortreal(32'h8000_0000);
    end
    dsample = db[0];
    ssample = sb[0];
  end
  always_comb begin
    db[0] = $bitstoreal(64'h4000_0000_0000_0000);
    sb[0] = $bitstoshortreal(32'h4000_0000);
    if (mode != 0) begin
      db[0] = da[0];
      sb[0] = sa[0];
    end
  end

  // 3. Whole-container replacement on queue and string-keyed associative array.
  bit [7:0] wa[$], wb[$], wsample;
  bit [7:0] aa[string], ab[string], asample;
  always_comb begin
    wa = '{2}; if (en) wa[0] = 11; wsample = wb[0];
    aa = '{"k": 2, default: 0}; if (en) aa["k"] = 11; asample = ab["k"];
  end
  always_comb begin
    wb = '{4}; if (en && wa[0] != 0) wb[0] = 13;
    ab = '{"k": 4, default: 0}; if (en && aa["k"] != 0) ab["k"] = 13;
  end

  // 4. Unpacked array, unpacked struct, and unpacked union queue elements.
  uarr_t zarr;
  uarr_t qa[$] = {zarr}, qb[$] = {zarr};
  wide_t pa;
  always_comb begin qa[0][0] = 160'd2; if (en) qa[0][0] = 160'd11; pa = qb[0][0]; end
  always_comb begin qb[0][0] = 160'd4; if (en && (|qa[0][0])) qb[0][0] = 160'd13; end

  ustruct_t zst;
  ustruct_t qsa[$] = {zst}, qsb[$] = {zst};
  wide_t ps;
  always_comb begin qsa[0].data = 160'd2; if (en) qsa[0].data = 160'd11; ps = qsb[0].data; end
  always_comb begin qsb[0].data = 160'd4; if (en && (|qsa[0].data)) qsb[0].data = 160'd13; end

  uunion_t zun;
  uunion_t qua[$] = {zun}, qub[$] = {zun};
  wide_t pu;
  always_comb begin qua[0].data = 160'd2; if (en) qua[0].data = 160'd11; pu = qub[0].data; end
  always_comb begin qub[0].data = 160'd4; if (en && (|qua[0].data)) qub[0].data = 160'd13; end

  initial begin
    #1 en = 1; mode = 1;
    #1 $display("ring=%0d %0d %0d:%0d %0d %0d", ra[0], rb[0], rc[0], rp, rq, rr);
       $display("real1=%016h %08h", $realtobits(dsample), $shortrealtobits(ssample));
       $display("whole=%0d %0d %0d:%0d %0d %0d", wa[0], wb[0], wsample, aa["k"], ab["k"], asample);
       $display("agg=%0d %0d %0d:%0d %0d %0d", qb[0][0], pa, qsb[0].data, ps, qub[0].data, pu);
    mode = 2; en = 0;
    #1 $display("ring0=%0d %0d %0d:%0d %0d %0d", ra[0], rb[0], rc[0], rp, rq, rr);
       $display("real2=%016h %08h", $realtobits(dsample), $shortrealtobits(ssample));
       $display("whole0=%0d %0d %0d:%0d %0d %0d", wa[0], wb[0], wsample, aa["k"], ab["k"], asample);
       $display("agg0=%0d %0d %0d:%0d %0d %0d", qb[0][0], pa, qsb[0].data, ps, qub[0].data, pu);
    $finish(0);
  end

  // CHECK: ring=11 13 15:15 11 13
  // CHECK-NEXT: real1=7ff8000000000001 7fc00001
  // CHECK-NEXT: whole=11 13 13:11 13 13
  // CHECK-NEXT: agg=13 13 13:13 13 13
  // CHECK-NEXT: ring0=2 4 6:6 2 4
  // CHECK-NEXT: real2=8000000000000000 80000000
  // CHECK-NEXT: whole0=2 4 4:2 4 4
  // CHECK-NEXT: agg0=4 4 4:4 4 4
endmodule
