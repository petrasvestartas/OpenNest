// web_send of web.h: hands a layout to the worker, which copies what it needs.
addToLibrary({
  web_send: function (kind, count, rows, a, b, c, d) {
    if (Module['onSend']) Module['onSend'](kind, HEAPF64.subarray(rows >> 3, (rows >> 3) + count * 9), a, b, c, d);
  },
});
