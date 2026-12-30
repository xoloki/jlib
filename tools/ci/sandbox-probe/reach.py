import socket, sys
s = socket.socket(socket.AF_UNIX)
s.settimeout(3)
s.connect(sys.argv[2] if sys.argv[1] == "path" else "\0" + sys.argv[2])
