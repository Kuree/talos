function automatic int count(input int n);
  return n + 8;
endfunction

sequence sibling_call;
  1 ##(count(2)) 1;
endsequence
