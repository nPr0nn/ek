"""Opens COUNT connections to HOST:PORT that never say anything, prints ready, and holds them until killed (20 s at most)."""
import socket
import sys
import time

host, port = sys.argv[1].rsplit(":", 1)
held = [socket.create_connection((host, int(port)), timeout=2) for _ in range(int(sys.argv[2]))]
print("ready", len(held), flush=True)
time.sleep(20)
