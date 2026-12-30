# What a user has running, for the sandbox to be kept from.
import os, socket, sys, time
def unix(name):
    s = socket.socket(socket.AF_UNIX); s.bind(name); s.listen(); return s
for p in sys.argv[1:]:
    if os.path.exists(p): os.unlink(p)
kept = [unix(p) for p in sys.argv[1:]] + [unix("\0user-probe"), socket.create_server(("127.0.0.1", 47391))]
print("listening", flush=True)
time.sleep(1500)
