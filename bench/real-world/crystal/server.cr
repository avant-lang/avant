# Real World HTTP JSON routing API server (Crystal: HTTP::Server + JSON::Builder).
require "http/server"
require "json"

port = (ARGV[0]? || "18405").to_i
server = HTTP::Server.new do |ctx|
  p = ctx.request.path
  if p == "/health"
    ctx.response.content_type = "application/json"
    ctx.response.print %({"status":"ok"})
  elsif p.starts_with?("/users/")
    id = p[7..].to_i64? || 0_i64
    ctx.response.content_type = "application/json"
    JSON.build(ctx.response) do |j|
      j.object do
        j.field "id", id
        j.field "name", "user_#{id}"
        j.field "active", true
        j.field "score", 985
      end
    end
  elsif p == "/sum" && ctx.request.method == "POST"
    body = ctx.request.body.try(&.gets_to_end) || ""
    a = 0_i64
    b = 0_i64
    begin
      any = JSON.parse(body)
      a = any["a"].as_i64
      b = any["b"].as_i64
    rescue
    end
    ctx.response.content_type = "application/json"
    ctx.response.print %({"sum":#{a + b}})
  elsif p == "/quit"
    ctx.response.print "bye"
    spawn { sleep 10.milliseconds; exit 0 }
  else
    ctx.response.status_code = 404
    ctx.response.print "not found"
  end
end
server.bind_tcp("127.0.0.1", port, reuse_port: true)
server.listen
