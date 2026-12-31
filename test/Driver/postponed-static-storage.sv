// RUN: not talos -O3 -DSTATIC_LOCAL %s -o %t 2>&1 | FileCheck %s --check-prefix=STATIC_LOCAL
// RUN: not talos -O0 -DIMPLICIT_STATIC %s -o %t 2>&1 | FileCheck %s --check-prefix=IMPLICIT_STATIC
// RUN: not talos -O3 -DAUTO_STATIC %s -o %t 2>&1 | FileCheck %s --check-prefix=AUTO_STATIC
// RUN: not talos -O3 -DPACKAGE %s -o %t 2>&1 | FileCheck %s --check-prefix=PACKAGE
// RUN: not talos -O3 -DCLASS_STATIC %s -o %t 2>&1 | FileCheck %s --check-prefix=CLASS_STATIC
// RUN: not talos -O3 -DMONITOR_STATIC %s -o %t 2>&1 | FileCheck %s --check-prefix=MONITOR_STATIC
// RUN: talos -O3 -DALLOWED %s -o %t.o3 && %t.o3 | FileCheck %s --check-prefix=ALLOWED
// RUN: talos -O3 --execution-tier=bytecode -DALLOWED %s -o %t.bc && %t.bc | FileCheck %s --check-prefix=ALLOWED

// IEEE 1800-2023 4.4.2.9, 6.21, 13.4.1, 13.4.2: writes to static variables of
// functions, static class properties, and package variables are refused at
// compile time in the Postponed region, while automatic locals, formal
// arguments, and implicit return variables stay allowed.

package P;
  int pv = 10;
  function int bump_local();
    static int pn = 0;
    pn++;
    return pn;
  endfunction
  function int bump_pkg();
    pv++;
    return pv;
  endfunction
endpackage

class C;
  static int cs = 20;
  int inst = 3;
  function int bump_static_prop();
    cs++;
    return cs;
  endfunction
  function int bump_method_local();
    static int m = 0;
    m++;
    return m;
  endfunction
endclass

module top;
  int observed;

  function int f_static_local();
    static int n = 0;
    n++;
    return n;
  endfunction

  function int f_implicit_static(int x);
    int k;
    k = x + 1;
    return k;
  endfunction

  function automatic int f_auto_static();
    static int sa = 0;
    sa++;
    return sa;
  endfunction

  function int f_allowed(int x);
    automatic int t = x + 1;
    for (int i = 0; i < 2; i++)
      t += i;
    x = t;
    f_allowed = x + 2;
  endfunction

  function void f_out(bit set, int v, output int y);
    if (set)
      y = v;
  endfunction

  function automatic int call_out(int v);
    int y;
    f_out(1, v, y);
    f_out(0, 0, y);
    return y;
  endfunction

  function int f_read_static();
    static int ro = 42;
    return ro;
  endfunction

  function int f_shadow(int x);
    begin
      static int x = 0;
      x++;
      return x;
    end
  endfunction

  function automatic int f_class_static();
    C c = new;
    return c.bump_static_prop();
  endfunction

  function automatic int f_class_method_local();
    C c = new;
    return c.bump_method_local();
  endfunction

  initial begin
`ifdef STATIC_LOCAL
    // STATIC_LOCAL: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.f_static_local.n', which is not allowed in the Postponed region
    // STATIC_LOCAL-NEXT: note: it happens here
    $strobe("%0d", f_static_local());
    // STATIC_LOCAL: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.f_shadow.x', which is not allowed in the Postponed region
    // STATIC_LOCAL-NEXT: note: it happens here
    $strobe("%0d", f_shadow(1));
`endif
`ifdef IMPLICIT_STATIC
    // IMPLICIT_STATIC: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.f_implicit_static.k', which is not allowed in the Postponed region
    // IMPLICIT_STATIC-NEXT: note: it happens here
    $strobe("%0d", f_implicit_static(3));
`endif
`ifdef AUTO_STATIC
    // AUTO_STATIC: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.f_auto_static.sa', which is not allowed in the Postponed region
    // AUTO_STATIC-NEXT: note: it happens here
    $strobe("%0d", f_auto_static());
`endif
`ifdef PACKAGE
    // PACKAGE: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'P::pv', which is not allowed in the Postponed region
    // PACKAGE-NEXT: note: it happens here
    $strobe("%0d", P::bump_pkg());
    // PACKAGE: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'P::bump_local.pn', which is not allowed in the Postponed region
    // PACKAGE-NEXT: note: it happens here
    $strobe("%0d", P::bump_local());
`endif
`ifdef CLASS_STATIC
    // CLASS_STATIC: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'C::cs', which is not allowed in the Postponed region
    // CLASS_STATIC-NEXT: note: it happens here
    $strobe("%0d", f_class_static());
    // CLASS_STATIC: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'C::bump_method_local.m', which is not allowed in the Postponed region
    // CLASS_STATIC-NEXT: note: it happens here
    $strobe("%0d", f_class_method_local());
`endif
`ifdef MONITOR_STATIC
    // MONITOR_STATIC: [[@LINE+2]]:{{[0-9]+}}): error: this changes 'top.f_static_local.n', which is not allowed in the Postponed region
    // MONITOR_STATIC-NEXT: note: it happens here
    $monitor("%0d", f_static_local());
`endif
`ifdef ALLOWED
    observed = f_allowed(1);
    $strobe("allowed %0d %0d %0d %0d", f_allowed(5), call_out(9), f_read_static(), f_allowed.x);
    #1 $display("kept %0d %0d", f_allowed.x, f_out.y);
    // ALLOWED: allowed 9 9 42 7
    // ALLOWED-NEXT: kept 3 0
`endif
  end
endmodule
