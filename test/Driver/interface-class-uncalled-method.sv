// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Methods of an interface class that nothing calls (IEEE 1800-2023 8.26) leave
// no gap in the numbers of the others.
module top;
  interface class I;
    pure virtual function int unusedFirst();
    pure virtual function int second();
    pure virtual function int unusedThird();
    pure virtual task fourth(output int x);
  endclass
  class C implements I;
    virtual function int unusedFirst(); return 1; endfunction
    virtual function int second(); return 2; endfunction
    virtual function int unusedThird(); return 3; endfunction
    virtual task fourth(output int x); #1 x = 4; endtask
  endclass
  class D implements I;
    virtual function int unusedFirst(); return 11; endfunction
    virtual function int second(); return 12; endfunction
    virtual function int unusedThird(); return 13; endfunction
    virtual task fourth(output int x); #1 x = 14; endtask
  endclass
  initial begin
    automatic C c = new;
    automatic D d = new;
    automatic I items[2];
    automatic int x;
    items[0] = c;
    items[1] = d;
    // CHECK: 2 4
    // CHECK-NEXT: 12 14
    foreach (items[i]) begin
      items[i].fourth(x);
      $display("%0d %0d", items[i].second(), x);
    end
  end
endmodule
