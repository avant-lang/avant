# HTTP::Server hello-world server for the five-language harness
# (bench/http/run.sh). Body "hello". GET /quit exits after answering: the
# answer is flushed and its connection closed, then the server closed (by a
# fiber the handler wakes), so `listen` returns and the program ends
# (before, an exit 50 ms later could come before the answer on a loaded
# machine).
require "http/server"

port = (ARGV[0]? || "18301").to_i
quit = Channel(Nil).new(1)
server = HTTP::Server.new do |ctx|
  if ctx.request.path == "/quit"
    ctx.response.content_type = "text/plain; charset=utf-8"
    ctx.response.print "bye"
    ctx.response.close
    quit.send(nil)
  else
    ctx.response.content_type = "text/plain; charset=utf-8"
    ctx.response.print "hello"
  end
end
server.bind_tcp "127.0.0.1", port
spawn do
  quit.receive
  server.close
end
server.listen
