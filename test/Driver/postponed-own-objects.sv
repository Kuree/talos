// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// What $strobe and $monitor call can pass an array through several const ref
// arguments and then an element of it, also where that element does not exist,
// and can change its own arrays, mailboxes and semaphores. None of this changes
// a variable of the design (IEEE 1800-2023 4.4.2.9, 7.8.7, 13.5.2).
// CHECK: strobe 3 7 0 7 0
// CHECK-NEXT: 0 3 7 0
// CHECK-NEXT: own 9 2 1 4 6 3 1
// CHECK-NEXT: 1 8 7 0
// CHECK-NEXT: '{8, 1, 2} '{1:7}
module top;
  int q[$] = '{3, 1, 2}, map[int] = '{1:7};
  function automatic int value(const ref int v);
    return v;
  endfunction
  function automatic int first(const ref int a[$]);
    return value(a[0]);
  endfunction
  function automatic int nested(const ref int a[$]);
    return first(a);
  endfunction
  function automatic int entry(const ref int a[int], input int k);
    return value(a[k]);
  endfunction
  class C;
    virtual function automatic int get(const ref int a[int], input int k);
      return value(a[k]);
    endfunction
  endclass
  class D extends C;
    virtual function automatic int get(const ref int a[int], input int k);
      return super.get(a, k);
    endfunction
  endclass
  D d = new;
  C c = d;
  function automatic void increment(ref int v);
    v++;
  endfunction
  function automatic int own_queue();
    int l[$];
    l = q;
    l.sort();
    l.push_back(8);
    increment(l[3]);
    return l[3];
  endfunction
  function automatic int own_map();
    int l[int];
    l = map;
    l[4] = 1;
    l.delete(1);
    increment(l[4]);
    return l[4];
  endfunction
  function automatic int own_size();
    int l[int];
    l = map;
    l.delete();
    l[3] = 1;
    return l.size();
  endfunction
  function automatic int own_mailbox();
    mailbox #(int) m = new;
    int r;
    void'(m.try_put(4));
    void'(m.try_get(r));
    return r;
  endfunction
  function automatic int own_nested();
    int l[$][$];
    l.push_back(q);
    l[0].push_back(6);
    return l[0][$];
  endfunction
  function automatic int own_argument(int l[$]);
    void'(l.pop_front());
    l.push_front(3);
    return l[0];
  endfunction
  function automatic int own_semaphore();
    semaphore s = new(1);
    return s.try_get();
  endfunction
  initial begin
    $strobe("strobe %0d %0d %0d %0d %0d", nested(q), entry(map, 1),
            entry(map, 5), c.get(map, 1), c.get(map, 6));
    $monitor("%0d %0d %0d %0d", $time, nested(q), entry(map, 1), entry(map, 5));
    #1 q[0] = 8;
    $strobe("own %0d %0d %0d %0d %0d %0d %0d", own_queue(), own_map(),
            own_size(), own_mailbox(), own_nested(), own_argument(q),
            own_semaphore());
    #1 $display("%p %p", q, map);
  end
endmodule
