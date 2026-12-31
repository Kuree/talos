// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 18.6.2 and 18.8. post_randomize() goes to the objects of the
// solve that are enabled when the call is due. A mode that a hook before it
// changes counts, and an object in two places has one call.
module top;
  typedef class Parent;
  typedef enum {NOTHING, SELF_OFF, OFF, ON, REPLACE, DEEP_OFF, MORE_OFF} act_t;
  int next_id;

  class Leaf;
    int id, post;
    rand bit [3:0] v;
    function new(); id = next_id++; endfunction
    function void post_randomize(); post++; endfunction
  endclass
  class Child;
    Parent owner;
    act_t pre_act, post_act;
    int id, post;
    rand Leaf leaf = new;
    rand bit [3:0] v;
    function new(); id = next_id++; endfunction
    extern function void act(act_t what);
    function void pre_randomize(); act(pre_act); endfunction
    function void post_randomize(); post++; act(post_act); endfunction
  endclass
  class Parent;
    rand Child one = new, two = new;
    rand Child more[2];
    act_t post_act;
    function new();
      one.owner = this;
      two.owner = this;
    endfunction
    function void act(act_t what);
      case (what)
        SELF_OFF: one.rand_mode(0);
        OFF: two.rand_mode(0);
        ON: two.rand_mode(1);
        REPLACE: two = new;
        DEEP_OFF: two.leaf.rand_mode(0);
        MORE_OFF: more.rand_mode(0);
      endcase
    endfunction
    function void post_randomize(); act(post_act); endfunction
  endclass
  function void Child::act(act_t what);
    owner.act(what);
  endfunction

  task run(string name, act_t pre_act, act_t parent_act, act_t post_act,
           bit off = 0, bit shared = 0);
    Parent p;
    Child old;
    int ok;
    p = new;
    old = p.two;
    p.one.pre_act = pre_act;
    p.one.post_act = post_act;
    p.post_act = parent_act;
    if (off) p.two.rand_mode(0);
    p.more[0] = shared ? p.two : new;
    p.more[1] = new;
    p.more[0].owner = p;
    p.more[1].owner = p;
    ok = p.randomize();
    $display("%s: %0d one %0d/%0d two %0d/%0d old %0d more %0d %0d", name, ok,
             p.one.post, p.one.leaf.post, p.two.post, p.two.leaf.post, old.post,
             p.more[0].post, p.more[1].post);
  endtask

  initial begin
    // CHECK: plain: 1 one 1/1 two 1/1 old 1 more 1 1
    run("plain", NOTHING, NOTHING, NOTHING);
    // CHECK: self off: 1 one 0/0 two 1/1 old 1 more 1 1
    run("self off", SELF_OFF, NOTHING, NOTHING);
    // CHECK: off before: 1 one 1/1 two 0/0 old 0 more 1 1
    run("off before", OFF, NOTHING, NOTHING);
    // CHECK: on before: 1 one 1/1 two 1/1 old 1 more 1 1
    run("on before", ON, NOTHING, NOTHING, 1);
    // CHECK: off by parent: 1 one 1/1 two 0/0 old 0 more 1 1
    run("off by parent", NOTHING, OFF, NOTHING);
    // CHECK: off by sibling: 1 one 1/1 two 0/0 old 0 more 1 1
    run("off by sibling", NOTHING, NOTHING, OFF);
    // CHECK: leaf off: 1 one 1/1 two 1/0 old 1 more 1 1
    run("leaf off", DEEP_OFF, NOTHING, NOTHING);
    // CHECK: leaf off late: 1 one 1/1 two 1/0 old 1 more 1 1
    run("leaf off late", NOTHING, NOTHING, DEEP_OFF);
    // CHECK: array off: 1 one 1/1 two 1/1 old 1 more 0 0
    run("array off", MORE_OFF, NOTHING, NOTHING);
    // The object of the solve has the call.
    // CHECK: new before: 1 one 1/1 two 1/1 old 0 more 1 1
    run("new before", REPLACE, NOTHING, NOTHING);
    // CHECK: new after: 1 one 1/1 two 0/0 old 1 more 1 1
    run("new after", NOTHING, REPLACE, NOTHING);
    // CHECK: shared: 1 one 1/1 two 1/1 old 1 more 1 1
    run("shared", NOTHING, NOTHING, NOTHING, 0, 1);
    // CHECK: shared off: 1 one 1/1 two 1/1 old 1 more 1 1
    run("shared off", OFF, NOTHING, NOTHING, 0, 1);
  end
endmodule
