// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.20.7, 18.5.3: in a range of a distribution, $ is the
// lowest or the highest value of the expression.
module top;
  typedef enum { A = 3, B = 9, C = 20 } letter_t;
  class item;
    rand int value;
    rand byte tight;
    rand bit [2:0] tiny;
    rand letter_t letter;
    rand int limit;
    rand bit enable;
    int state = -100;
    constraint above { value dist {[5:$] := 1}; value < 8; }
    constraint below { tight dist {[$:state] :/ 1, 7 := 1}; }
    constraint whole { tiny dist {[6:$] := 1, [$:1] := 3}; }
    constraint named { letter dist {[4:$] :/ 1}; }
    constraint random { limit inside {[1:3]}; enable -> limit dist {[2:$] :/ 1}; }
  endclass
  initial begin
    item it;
    int value[int], tiny[int], letter[int];
    bit low, seven, bad;
    it = new;
    repeat (200) begin
      if (!it.randomize()) $display("failed");
      value[it.value]++;
      tiny[it.tiny]++;
      letter[it.letter]++;
      low |= it.tight < -100;
      seven |= it.tight == 7;
      bad |= it.tight > -100 && it.tight != 7;
      bad |= it.enable && it.limit < 2;
    end
    foreach (value[i]) $write("%0d ", i);
    foreach (tiny[i]) $write("%0d ", i);
    foreach (letter[i]) $write("%0d ", i);
    $display("%b%b%b", low, seven, bad);
  end
endmodule

// CHECK: 5 6 7 0 1 6 7 9 20 110
