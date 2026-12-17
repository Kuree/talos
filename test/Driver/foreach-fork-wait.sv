// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 12.7.3, 9.3.2, 9.4.3: a process forked in a foreach loop
// waits on an expression that reads the loop variable, or an automatic copy
// of it declared in the loop body, as does the loop itself. The loop
// variable can be a class handle or an event, the key of an associative
// array (7.8.3, 7.8.5). A wait on the triggered state of an event key, of a
// cast of it, of a min:typ:max selecting it (11.11), or of an assignment of
// it (11.3.6), wakes when it is triggered; a condition that reads only the
// key's entry is evaluated again only when the entry changes (15.5.3).

class Key;
  int id;
  function new(int id);
    this.id = id;
  endfunction
endclass

typedef event ev_t;

module top;
  int keyed[Key];
  int byevent[event];
  event e;
  event other;
  int evals;
  function automatic bit counted(int value);
    evals++;
    return value == 5;
  endfunction
  int h[$] = '{0, 0};
  int g[$] = '{0, 0};
  int s[$] = '{0, 0};
  initial begin
    foreach (h[i]) begin
      automatic int j = i;
      fork wait (h[j] == j + 5) $display("%0t copy j=%0d", $time, j); join_none
    end
  end
  initial begin
    foreach (g[i]) begin
      fork wait (g[i] == 5) $display("%0t index i=%0d", $time, i); join_none
      #2;
    end
  end
  initial begin
    Key key;
    key = new(9);
    keyed[key] = 0;
    foreach (keyed[k])
      fork
        wait (keyed[k] == 5) $display("%0t key id=%0d", $time, k.id);
      join_none
    #7 keyed[key] = 5;
  end
  initial begin
    byevent[e] = 0;
    foreach (byevent[k])
      fork wait (k.triggered) $display("%0t event key", $time); join_none
    foreach (byevent[k])
      fork wait (ev_t'(k).triggered) $display("%0t cast key", $time); join_none
    foreach (byevent[k])
      fork
        wait ((other:k:other).triggered) $display("%0t selected key", $time);
      join_none
    foreach (byevent[k])
      fork
        begin
          automatic event copy;
          wait (((copy = k)).triggered) $display("%0t assigned key", $time);
        end
      join_none
    foreach (byevent[k])
      fork
        wait (counted(byevent[k]))
          $display("%0t entry evals=%0d", $time, evals);
      join_none
    #7 -> e;
    #1 byevent[e] = 5;
  end
  initial begin
    foreach (s[i]) begin
      automatic int j = i;
      wait (s[j] == j + 5) $display("%0t in order j=%0d", $time, j);
    end
  end
  initial begin
    #1 h[1] = 6;
    #1 h[0] = 5;
    #1 g[0] = 5;
    #1 g[1] = 5;
    #1 s[1] = 6;
    #1 s[0] = 5;
    #3 $display("%0t end", $time);
    $finish;
  end
endmodule

// CHECK: 1 copy j=1
// CHECK-NEXT: 2 copy j=0
// CHECK-NEXT: 3 index i=0
// CHECK-NEXT: 4 index i=1
// CHECK-NEXT: 6 in order j=0
// CHECK-NEXT: 6 in order j=1
// CHECK-DAG: 7 key id=9
// CHECK-DAG: 7 event key
// CHECK-DAG: 7 cast key
// CHECK-DAG: 7 selected key
// CHECK-DAG: 7 assigned key
// CHECK: 8 entry evals=2
// CHECK-NEXT: 9 end
