import $ from "jquery";
window.$ = $;
window.jQuery = $;

import "bootstrap";

// only the languages used in the pages, "sh" is an alias of bash
import hljs from "highlight.js/lib/core";
import bash from "highlight.js/lib/languages/bash";
import c from "highlight.js/lib/languages/c";
import elixir from "highlight.js/lib/languages/elixir";
hljs.registerLanguage("bash", bash);
hljs.registerLanguage("c", c);
hljs.registerLanguage("elixir", elixir);
$(function () {
    hljs.highlightAll();
});

import "./doc";

import "./kmx_anim";
import "./pixel";
