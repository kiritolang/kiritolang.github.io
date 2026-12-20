# Web server, keyword-argument edition

This is [`webserver`](../webserver) with its arguments passed by name (`f(param = value)`) wherever the callee has named
parameters: user functions, class constructors and methods, methods of built-in types
(`xs.sort(reverse = True)`) and of native objects, and standard-library functions. It shows that keyword
arguments work the same way for every kind of callable.

The layout, the behaviour and the tests are those of the original; see its README.

## Running

```sh
cmake --preset release && cmake --build build-release --target ki    # build the interpreter first

python3 examples/big_projects/webserver_kwargs/test_client.py --ki "$PWD/build-release/ki"
python3 examples/big_projects/webserver_kwargs/test_concurrent.py --ki "$PWD/build-release/ki"

# or run the server by hand
ki --lib examples/big_projects/webserver_kwargs/lib \
   examples/big_projects/webserver_kwargs/server.ki 127.0.0.1 8080 \
   examples/big_projects/webserver_kwargs/static
```
