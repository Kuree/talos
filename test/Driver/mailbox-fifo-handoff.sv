// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: not %t 2>&1 | FileCheck %s --match-full-lines

// IEEE 1800-2023 15.4.5: the waiting queue of a mailbox is FIFO. A message
// goes to the process that is already blocked, and an operation that comes
// later in the same time step sees the mailbox without it.
module top;
  mailbox #(int) many = new, both = new, one = new(1), full = new(1);
  mailbox #(int) killed = new, watched = new;
  mailbox loose = new, other = new, peeked = new, again = new;
  process first, second;
  int x[14], ok, y;
  string text, word;

  initial #1 begin many.get(x[0]); $display("many: first %0d", x[0]); end
  initial #2 begin many.get(x[1]); $display("many: second %0d", x[1]); end
  initial #1 begin both.peek(x[2]); $display("both: peek %0d", x[2]); end
  initial #2 begin both.get(x[3]); $display("both: get %0d", x[3]); end
  initial #1 begin one.get(x[4]); $display("one: get %0d", x[4]); end
  initial begin full.put(1); #1 full.put(2); $display("full: put 2"); end
  initial #2 begin full.put(3); $display("full: put 3"); end
  initial begin first = process::self(); #1 killed.get(x[5]); $display("BAD"); end
  initial #2 begin killed.get(x[6]); $display("killed: next %0d", x[6]); end
  initial begin second = process::self(); #1 watched.get(x[7]); $display("BAD"); end
  initial #1 begin wait (watched.num() == 1); $display("watched: num 1"); end
  initial #1 begin loose.get(x[8]); $display("loose: get %0d", x[8]); end
  initial #1 begin other.get(text); $display("other: string"); end
  initial #2 begin other.get(x[9]); $display("other: int %0d", x[9]); end
  initial #1 begin peeked.peek(x[10]); $display("peeked: peek %0d", x[10]); end
  initial #1 begin
    again.get(word); $display("again: string");
    again.get(x[11]); $display("again: first %0d", x[11]);
  end
  initial #2 begin again.get(x[12]); $display("again: second %0d", x[12]); end

  initial begin
    // CHECK: many: try_get 1 3, num 0
    // CHECK-NEXT: many: first 1
    // CHECK-NEXT: many: second 2
    #10 many.put(1); many.put(2); many.put(3); ok = many.try_get(y);
    $display("many: try_get %0d %0d, num %0d", ok, y, many.num());
    // A peek leaves the message for the get behind it (15.4.7).
    // CHECK-NEXT: both: try_get 0
    // CHECK-NEXT: both: peek 5
    // CHECK-NEXT: both: get 5
    #1 both.put(5); ok = both.try_get(y); $display("both: try_get %0d", ok);
    // The message on its way to the blocked get leaves room for one more.
    // CHECK-NEXT: one: try_put 1 0, num 1
    // CHECK-NEXT: one: get 7
    // CHECK-NEXT: one: try_get 1 8
    #1 one.put(7); ok = one.try_put(8);
    $display("one: try_put %0d %0d, num %0d", ok, one.try_put(9), one.num());
    #1 ok = one.try_get(y); $display("one: try_get %0d %0d", ok, y);
    // Room goes to the put that is already blocked.
    // CHECK-NEXT: full: get 1, try_put 0
    // CHECK-NEXT: full: put 2
    // CHECK-NEXT: full: get 2
    // CHECK-NEXT: full: put 3
    // CHECK-NEXT: full: get 3
    #1 full.get(y); ok = full.try_put(4);
    $display("full: get %0d, try_put %0d", y, ok);
    #1 full.get(y); $display("full: get %0d", y);
    #1 full.get(y); $display("full: get %0d", y);
    // The message of a killed process goes back to the mailbox.
    // CHECK-NEXT: killed: next 3
    #1 killed.put(3); first.kill();
    // CHECK-NEXT: watched: num 1
    #1 watched.put(4); second.kill();
    // CHECK-NEXT: loose: try_get 1 7
    // CHECK-NEXT: loose: get 6
    #1 loose.put(6); loose.put(7); ok = loose.try_get(y);
    $display("loose: try_get %0d %0d", ok, y);
    // A get of the wrong type is a run-time error and leaves the message,
    // which the next blocked get then receives.
    // CHECK: other: string
    // CHECK-NEXT: other: int 8
    #1 other.put(8);
    // An untyped try_get or get also leaves the message to the blocked peek.
    // CHECK-NEXT: peeked: try_get 0 77, num 1
    // CHECK-NEXT: peeked: peek 42
    // CHECK-NEXT: peeked: get 42, num 0
    #1 peeked.put(42); y = 77; ok = peeked.try_get(y);
    $display("peeked: try_get %0d %0d, num %0d", ok, y, peeked.num());
    peeked.get(y); $display("peeked: get %0d, num %0d", y, peeked.num());
    // The get that follows one of the wrong type waits behind the others.
    // CHECK: again: string
    // CHECK-NEXT: again: second 1
    // CHECK-NEXT: again: first 2
    // CHECK-NEXT: end
    #1 again.put(1);
    #1 again.put(2);
    #1 $display("end");
    $finish;
  end
endmodule
