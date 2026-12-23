// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A character of a string is an integral expression, which an event control can
// wait for, with an edge or an iff too (IEEE 1800-2023 6.16, 9.4.2). Each line
// counts the events since the last.

module top;
  class item;
    string s = "ab";
  endclass
  string s = "ab";
  string list[2];
  item it = new;
  int k, n[6];

  always @(s[1]) n[0]++;
  always @(s[k]) n[1]++;
  always @(posedge s[0]) n[2]++;
  always @(s[1] iff k == 0) n[3]++;
  always @(list[1][0], it.s[1]) n[4]++;
  always begin
    wait (s[0] == "x");
    n[5]++;
    wait (s[0] != "x");
  end

  task show(string what);
    #1 $display("%s: %0d %0d %0d %0d %0d %0d", what, n[0], n[1], n[2], n[3],
                n[4], n[5]);
    n = '{default: 0};
  endtask

  initial begin
    // CHECK: start: 0 0 0 0 0 0
    show("start");
    // CHECK-NEXT: longer: 0 0 0 0 0 0
    s = "abc";
    show("longer");
    // CHECK-NEXT: character: 1 0 0 1 0 0
    s[1] = "x";
    show("character");
    // CHECK-NEXT: index: 0 1 0 0 0 0
    k = 1;
    show("index");
    // CHECK-NEXT: even: 0 0 0 0 0 0
    s[0] = "d";
    show("even");
    // CHECK-NEXT: shorter: 1 1 0 0 0 0
    s = "d";
    show("shorter");
    // CHECK-NEXT: odd: 1 1 0 0 0 1
    s = "xy";
    show("odd");
    // CHECK-NEXT: edge: 0 0 1 0 0 0
    s[0] = "a";
    show("edge");
    // CHECK-NEXT: element: 0 0 0 0 1 0
    list[1] = "q";
    show("element");
    // CHECK-NEXT: property: 0 0 0 0 1 0
    it.s = "aq";
    show("property");
    $finish(0);
  end
endmodule
