// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.6.2, 9.7: a class method (direct, virtual, or static) that
// disables a named block and can kill a process works when called inside an
// event expression or directly.

module top;
  process o1, o2;
  int x, y, a1, b1, a2, b2, o1_done, o2_done, direct_t;
  bit pick = 1;

  initial begin : zz1
    begin : blk
      #50;
    end
    a1 = $time;
  end

  initial begin : zz2
    begin : blk
      #50;
    end
    a2 = $time;
  end

  initial begin : zz3
    begin : blk
      #50;
    end
    direct_t = $time;
  end

  initial begin
    o1 = process::self();
    #50;
    o1_done = 1;
  end

  initial begin
    o2 = process::self();
    #50;
    o2_done = 1;
  end

  class C;
    int cnt;
    function int ck(int v);
      cnt++;
      if (v) begin
        disable zz1.blk;
        if (v > 5)
          o1.kill();
      end
      return v;
    endfunction
    function void stop_direct(int v);
      if (v) begin
        disable zz3.blk;
        if (v > 5)
          o1.kill();
      end
    endfunction
  endclass

  class Base;
    virtual function int vck(int v);
      return v;
    endfunction
  endclass

  class Derived extends Base;
    virtual function int vck(int v);
      if (v) begin
        disable zz2.blk;
        if (v > 5)
          o2.kill();
      end
      return v;
    endfunction
  endclass

  C k = new;
  Base poly;

  initial begin
    @(k.ck(x));
    b1 = $time;
  end

  initial begin
    static Base bb = new;
    static Derived dd = new;
    poly = pick ? Base'(dd) : bb;
    #1 @(poly.vck(y));
    b2 = $time;
  end

  initial begin
    #2 x = 1;
    #2 y = 7;
    #2 k.stop_direct(1);
    #60;
    // CHECK: 2 2 2 1 4 4 0 KILLED 6
    $display("%0d %0d %0d %0d %0d %0d %0d %s %0d",
             a1, b1, k.cnt, o1_done, a2, b2, o2_done, o2.status().name(),
             direct_t);
  end
endmodule
