// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.11: the arguments of randomize() are the complete set of
// random variables, so a rand array that they leave out is a state variable
// and a constraint reads its size. With null (18.11.1) every property is one.
class Packet;
  rand int a;
  rand int data[];
  rand int queue[$];
  constraint sizes { data.size == 3; queue.size() <= data.size(); }
  constraint value { a == data.size() * 10 + queue.size(); }
endclass
class Leaf;
  rand int data[];
  constraint sizes { data.size() == 2; }
endclass
class Node;
  rand int data[];
  rand Leaf next;
  constraint sizes { data.size() == 2; }
endclass
class Reached;
  rand int data[];
  rand int a;
  constraint value { a == this.data.size(); }
endclass
class Holder;
  rand Reached h;
  rand Reached list[2];
  rand int k, m;
  constraint value { k == h.data.size(); m == list[1].data.size() + 10; }
endclass
class Link;
  rand int data[];
  rand Link next;
  rand int k;
  constraint sizes { data.size() == 2; if (next != null) k == next.data.size(); }
endclass
module top;
  initial begin
    automatic Packet p = new;
    automatic Node n = new;
    automatic Reached d = new;
    automatic Holder o = new;
    automatic Link l = new;
    // CHECK: empty 0
    $display("empty %0d", p.randomize(a));
    p.data = '{7, 8, 9};
    p.queue = '{5};
    // CHECK: listed 1 31 7 1
    $display("listed %0d %0d %0d %0d", p.randomize(a), p.a, p.data[0],
             p.queue.size());
    // CHECK: checker 1
    $display("checker %0d", p.randomize(null));
    p.queue.push_back(6);
    // CHECK: checker 0
    $display("checker %0d", p.randomize(null));
    // The array is random again when it is listed or nothing is.
    p.data = new[1];
    p.queue.delete();
    p.a = 30;
    // CHECK: array 1 3
    $display("array %0d %0d", p.randomize(data), p.data.size());
    // CHECK: all 1 3 1
    $display("all %0d %0d %0d", p.randomize(), p.data.size(),
             p.a == 30 + p.queue.size());
    // The array of an object that is random stays random, this one's not.
    n.next = new;
    n.data = new[2];
    // CHECK: object 1 2 2
    $display("object %0d %0d %0d", n.randomize(next), n.data.size(),
             n.next.data.size());
    n.data = new[1];
    // CHECK: object 0
    $display("object %0d", n.randomize(next));
    // The object can be named, and an unlisted handle is a state variable too.
    d.data = new[2];
    // CHECK: this 1 2
    $display("this %0d %0d", d.randomize(a), d.a);
    o.h = new;
    o.h.data = new[3];
    o.list[1] = new;
    o.list[1].data = new[5];
    // CHECK: handle 1 3 15
    $display("handle %0d %0d %0d", o.randomize(k, m), o.k, o.m);
    // The same property of two objects: only this one's is listed.
    l.next = new;
    l.next.data = new[7];
    // CHECK: next 1 7 2 7
    $display("next %0d %0d %0d %0d", l.randomize(data, k), l.k, l.data.size(),
             l.next.data.size());
  end
endmodule
