// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// $monitor displays its list each time an argument has another value (IEEE
// 1800-2023 21.2.3), also where a method reads it from properties: of the
// object, of one it refers to, and of one that takes its place.
module top;
  class Inner;
    int n = 1;
  endclass
  class Base;
    int p = 1;
    Inner inner = new;
    function int plain(); return p; endfunction
    virtual function int get(); return p; endfunction
  endclass
  class Derived extends Base;
    virtual function int get(); return p + inner.n * 10; endfunction
  endclass
  Base a = new;
  Derived d = new;
  // A class that $strobe cannot reach through these handles may write.
  class Unrelated;
    int count;
    virtual function int get(); count++; return count; endfunction
  endclass
  Unrelated unrelated = new;
  initial begin
    // CHECK: 0 1 1
    $monitor("%0t %0d %0d", $time, a.plain(), a.get());
    // CHECK-NEXT: 1 2 2
    #1 a.p = 2;
    // CHECK-NEXT: 2 1 11
    #1 a = d;
    // CHECK-NEXT: 3 1 21
    #1 d.inner.n = 2;
    // CHECK-NEXT: 4 1 51
    #1 begin
      d.inner = new;
      d.inner.n = 5;
    end
    // CHECK-NEXT: 5 7 57
    #1 d.p = 7;
    #1 void'(unrelated.get());
    // CHECK-NEXT: strobe 57
    // CHECK-NOT: {{.}}
    $strobe("strobe %0d", a.get());
    #1 $finish(0);
  end
endmodule
