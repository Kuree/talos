// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: not %t.o3 +BAD 2>&1 | FileCheck %s --check-prefix=BAD --implicit-check-not=size
// RUN: not %t.o3 +AFTER 2>&1 | FileCheck %s --check-prefix=AFTER --implicit-check-not=size
// RUN: not %t.o3 +VIRT 2>&1 | FileCheck %s --check-prefix=VIRT --implicit-check-not=size
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: not %t.bc +BAD 2>&1 | FileCheck %s --check-prefix=BAD --implicit-check-not=size
// RUN: not %t.bc +VIRT 2>&1 | FileCheck %s --check-prefix=VIRT --implicit-check-not=size

// A dead write in the same function or an unused virtual override does not
// disable the private copy for a missing const-ref element of a module
// associative array, while each explicit write keeps its check (4.4.2.9, 7.8.7).
// CHECK: read 0 0 0
// CHECK-NEXT: size 0 1
// BAD: function 'get_before' changes 'top.a' during $strobe
// AFTER: function 'get_after' changes 'top.b' during $strobe
// VIRT: function 'get' changes 'top.a' during $strobe
module top;
  int a[int], b[int];
  function automatic int see(const ref int v);
    return v;
  endfunction
  function automatic int get_before(bit bad);
    if (bad) a[1] = 1;
    return see(a[7]);
  endfunction
  function automatic int get_after(bit bad);
    int r = see(b[7]);
    if (bad) b[1] = 1;
    return r;
  endfunction
  class A;
    virtual function int get();
      return see(a[7]);
    endfunction
  endclass
  class B extends A;
    virtual function int get();
      a[1] = 1;
      return 1;
    endfunction
  endclass
  A obj = new;
  B other = new;
  initial begin
    b[2] = 5;
    if ($test$plusargs("VIRT")) obj = other;
    $strobe("read %0d %0d %0d",
            get_before($test$plusargs("BAD")),
            get_after($test$plusargs("AFTER")),
            obj.get());
    #1 $display("size %0d %0d", a.size(), b.size());
  end
endmodule
