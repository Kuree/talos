// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.wk && %t.wk | FileCheck %s
// RUN: %talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck --check-prefix=TWOSTATE %s

// IEEE 1800-2023 7.4.5 Table 7-1, 7.8.6, 7.9.11, 13.5.2:
// Writes through an invalid associative key or out-of-range index change
// nothing and never mutate a user default; reads of a default queue in an
// out-of-bounds row (including via const ref and $) return the default without
// terminating simulation.

module top;
  typedef struct { int q[$]; } RPlain;
  typedef struct { logic [3:0] a; } KeyS;
  typedef struct { int q[$] = '{13, 23}; } RDef;
  typedef struct { RDef a[2]; } TDef;
  typedef struct { RPlain a[2]; } TPlain;
  typedef int IntQ[$];

  RPlain m4[logic [3:0]], mStruct[KeyS], mWild[*], seed;
  IntQ mDirect[logic [3:0]];
  logic [3:0] k = 4'bx001;
  KeyS ks = '{a: 4'bx001}, ks3 = '{a: 4'd3};

  TDef md[int], blankDef;
  TPlain mp[int], blankPlain;
  RDef dd[];
  RPlain dp[];
  int j = 3;

  task automatic setv(ref int x);
    x = 18;
  endtask

  task automatic setq(ref int q[$]);
    q.push_back(19);
    q[0] = 18;
  endtask

  task automatic setr(ref RPlain r);
    r.q[0] = 18;
  endtask

  function automatic int get(const ref int x);
    return x;
  endfunction

  initial begin
    // Invalid keys with user defaults: element, queue, struct, struct-key,
    // wildcard-key, and direct assoc-of-queue references.
    seed.q = '{7};
    m4 = '{default: seed};
    mStruct = '{default: seed};
    mWild = '{default: seed};
    mDirect = '{default: '{7}};

    setv(m4[k].q[0]);
    setq(m4[k].q);
    setr(m4[k]);
    setv(mStruct[ks].q[0]);
    setv(mWild[k].q[0]);
    setq(mDirect[k]);

    // CHECK: inv4 7 7 0 7
    // TWOSTATE: inv4 7 7 1 18
    $display("inv4 %0d %0d %0d %0d", seed.q[0], m4[3].q[0], m4.num(),
             m4[k].q[0]);
    // CHECK: invs 7 7 0 7
    // TWOSTATE: invs 7 7 1 18
    $display("invs %0d %0d %0d %0d", seed.q[0], mStruct[ks3].q[0],
             mStruct.num(), mStruct[ks].q[0]);
    // CHECK: invw 7 7 0 7
    // TWOSTATE: invw 7 7 1 18
    $display("invw %0d %0d %0d %0d", seed.q[0], mWild[3].q[0], mWild.num(),
             mWild[k].q[0]);
    // CHECK: invd 7 0 7
    // TWOSTATE: invd 7 1 18
    $display("invd %0d %0d %0d", mDirect[3][0], mDirect.num(), mDirect[k][0]);

    // Out-of-bounds rows with explicit queue defaults (fixed & dynamic array)
    // and without explicit defaults.
    blankDef.a[0].q = '{11};
    md[1] = blankDef;
    dd = new[2];
    dd[0].q = '{11};
    blankPlain.a[0].q = '{11};
    mp[1] = blankPlain;
    dp = new[1];
    dp[0].q = '{11};

    // CHECK: oobf 23 23 23 1
    // TWOSTATE: oobf 23 23 23 1
    $display("oobf %0d %0d %0d %0d", md[1].a[j].q[1], get(md[1].a[j].q[1]),
             get(md[1].a[j].q[$]), md.num());
    // CHECK: oobd 23 23 23 2
    // TWOSTATE: oobd 23 23 23 2
    $display("oobd %0d %0d %0d %0d", dd[j].q[1], get(dd[j].q[1]),
             get(dd[j].q[$]), dd.size());
    // CHECK: oob0 0 0 0 1
    // TWOSTATE: oob0 0 0 0 1
    $display("oob0 %0d %0d %0d %0d", get(mp[1].a[j].q[1]),
             get(mp[1].a[j].q[$]), get(dp[j].q[1]), mp.num());
  end
endmodule
