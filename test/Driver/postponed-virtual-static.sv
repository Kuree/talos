// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: %t.2s | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 4.4.2.9, 6.21, 8.20, 13.4.2, 21.2.2, 21.2.3: private copies
// of static subroutine state pass through monomorphic, polymorphic, and chained
// virtual method calls in $strobe and $monitor without modifying design state.
// CHECK: strobe 23 23 23 23 10 11 12 13
// CHECK-NEXT: mon 23 11
// CHECK-NEXT: mon 14 11
// CHECK-NEXT: saved 10
module top;
  bit which = 1;

  function automatic void noop();
  endfunction

  function automatic void child_out(output int x);
    x = 23;
  endfunction

  function void decode_case(output int y);
    case (which)
      0: y = 14;
      default: y = 23;
    endcase
  endfunction

  function void decode_repeat(output int y);
    repeat (1) y = 23;
  endfunction

  function void decode_after(output int y);
    y = 23;
    noop();
  endfunction

  function void decode_split(output int y);
    y[31:16] = 0;
    y[15:0] = which ? 16'd23 : 16'd14;
  endfunction

  function void decode_child(output int y);
    child_out(y);
  endfunction

  function void bump_step(bit init, int v, output int c);
    if (init)
      c = v;
    else
      c += 1;
  endfunction

  function automatic int bump();
    int c;
    bump_step(0, 0, c);
    return c;
  endfunction

  class Base;
    virtual function int get();
      return 10;
    endfunction
  endclass

  class Derived extends Base;
    virtual function int get();
      return bump();
    endfunction
  endclass

  class Wrapper;
    virtual function int forward(Base b);
      return b.get();
    endfunction
    virtual function int read_case();
      int t;
      decode_case(t);
      return t;
    endfunction
    virtual function int read_repeat();
      int t;
      decode_repeat(t);
      return t;
    endfunction
    virtual function int read_after();
      int t;
      decode_after(t);
      return t;
    endfunction
    virtual function int read_split();
      int t;
      decode_split(t);
      return t;
    endfunction
    virtual function int read_child();
      int t;
      decode_child(t);
      return t;
    endfunction
  endclass

  Wrapper w = new;
  Base b_base = new;
  Derived d = new;
  Base b_der;

  initial begin
    int tmp;
    bump_step(1, 10, tmp);
    b_der = d;
    $strobe("strobe %0d %0d %0d %0d %0d %0d %0d %0d",
            w.read_case(), w.read_repeat(), w.read_after(), w.read_child(),
            b_base.get(), b_der.get(), b_der.get(), w.forward(b_der));
    #1 $monitor("mon %0d %0d", w.read_split(), b_der.get());
    #1 which = 0;
    #1 $monitoroff;
    $display("saved %0d", bump_step.c);
    $finish(0);
  end
endmodule
