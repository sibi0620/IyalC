use std::io::{self, BufRead, BufReader, Read, Write};
use iyal_lsp::LspServer;

fn main() {
    let stdin = io::stdin();
    let stdout = io::stdout();
    let mut reader = BufReader::new(stdin.lock());
    let mut out = stdout.lock();
    let mut server = LspServer::new();

    loop {
        let mut content_length: Option<usize> = None;
        let mut line = String::new();
        loop {
            line.clear();
            let n = match reader.read_line(&mut line) {
                Ok(n) => n,
                Err(_) => return,
            };
            if n == 0 {
                return;
            }
            let trimmed = line.trim();
            if trimmed.is_empty() {
                break;
            }
            if let Some(rest) = trimmed.strip_prefix("Content-Length:") {
                if let Ok(len) = rest.trim().parse::<usize>() {
                    content_length = Some(len);
                }
            }
        }

        let Some(len) = content_length else { continue };
        let mut buf = vec![0u8; len];
        if reader.read_exact(&mut buf).is_err() {
            return;
        }
        let Ok(payload) = std::str::from_utf8(&buf) else { continue };
        let responses = server.handle_raw(payload);
        for resp in responses {
            let encoded = resp.encode();
            let frame = format!("Content-Length: {}\r\n\r\n{}", encoded.len(), encoded);
            let _ = out.write_all(frame.as_bytes());
            let _ = out.flush();
        }
        if server.exit_requested {
            break;
        }
    }
}
