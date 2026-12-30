import socket, threading
s = socket.create_server(("127.0.0.1", 0))
threading.Thread(target=lambda: s.accept()[0].sendall(b"x"), daemon=True).start()
assert socket.create_connection(s.getsockname(), 3).recv(1) == b"x"
