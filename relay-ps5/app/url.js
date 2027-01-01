// SPDX-License-Identifier: GPL-3.0-or-later
// The JavaScript engine here has no URL. The desktop's recommend.js reads only these two parts of one.
globalThis.URL ||= class {
  constructor(text) {
    const parts = String(text).match(/^https?:\/\/(?:[^/?#@]*@)?([^/?#:]+)(?::\d+)?([^?#]*)/i);
    if (!parts) throw new TypeError('Not a web address');
    this.hostname = parts[1].toLowerCase();
    this.pathname = parts[2] || '/';
  }
};
