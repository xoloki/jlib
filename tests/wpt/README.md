# web-platform-tests

The tree construction tests browsers share, from <https://github.com/web-platform-tests/wpt> at commit `c829875e8ef57f93ff946726a51b410bc942be0d`, under the BSD licence in [LICENSE.md](LICENSE.md). They were html5lib-tests' until that project handed them over; its tokenizer tests stayed behind and are in [../html5lib](../html5lib).

`parsing/` is the `.dat` files of `html/syntax/parsing/resources`, exactly as they are upstream, and the README that describes their format. `util_html_tree_test` runs them.
