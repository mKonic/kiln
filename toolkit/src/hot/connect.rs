//! The debug connection to a running app (connect/src/kiln/connect/Connect.cpp).
use std::io::{Read, Write};
use std::net::TcpStream;
use std::os::unix::net::UnixStream;
use std::path::Path;
use std::time::{Duration, Instant};

use anyhow::{Context, Result, bail};

use crate::device::Device;
use crate::ui;

trait Stream: Read + Write + Send {}
impl<T: Read + Write + Send> Stream for T {}

pub struct Connection {
    stream: Box<dyn Stream>,
    /// The adb port to give back.
    forward: Option<(Device, u16)>,
}

impl Connection {
    /// Waits for the app to listen, as it does once its window exists.
    fn wait(patience: Duration, mut open: impl FnMut() -> Result<Box<dyn Stream>>, forward: Option<(Device, u16)>) -> Result<Connection> {
        let until = Instant::now() + patience;
        loop {
            let error = match open() {
                Ok(stream) => {
                    // adb accepts before it knows whether the app listens: only an answer tells.
                    let mut connection = Connection { stream, forward: None };
                    match connection.call("hello", b"") {
                        Ok(_) => {
                            connection.forward = forward;
                            return Ok(connection);
                        }
                        Err(e) => e,
                    }
                }
                Err(e) => e,
            };
            if Instant::now() > until {
                return Err(error.context("the app does not answer"));
            }
            std::thread::sleep(Duration::from_millis(50));
        }
    }

    pub fn desktop(socket: &Path, patience: Duration) -> Result<Connection> {
        Connection::wait(patience, || Ok(Box::new(UnixStream::connect(socket)?)), None)
    }

    pub fn device(device: &Device, package: &str, patience: Duration) -> Result<Connection> {
        let port: u16 = ui::output(device.adb().args(["forward", "tcp:0", &format!("localabstract:kiln.{package}")]))?.trim().parse()?;
        let connection = Connection::wait(patience, || {
            let stream = TcpStream::connect(("127.0.0.1", port))?;
            stream.set_nodelay(true)?;
            Ok(Box::new(stream))
        }, Some((device.clone(), port)));
        if connection.is_err() {
            let _ = device.adb().args(["forward", "--remove", &format!("tcp:{port}")]).output();
        }
        connection
    }

    pub fn call(&mut self, method: &str, argument: &[u8]) -> Result<String> {
        let mut request = Vec::with_capacity(argument.len() + method.len() + 5);
        request.extend(((method.len() + 1 + argument.len()) as u32).to_le_bytes());
        request.extend(method.as_bytes());
        request.push(b'\n');
        request.extend(argument);
        self.stream.write_all(&request)?;
        let mut size = [0; 4];
        self.stream.read_exact(&mut size)?;
        let mut answer = vec![0; u32::from_le_bytes(size) as usize];
        self.stream.read_exact(&mut answer)?;
        let answer = String::from_utf8_lossy(&answer);
        let (state, text) = answer.split_once('\n').context("an answer without its state")?;
        if state != "ok" {
            bail!("{text}");
        }
        Ok(text.into())
    }
}

impl Drop for Connection {
    fn drop(&mut self) {
        if let Some((device, port)) = &self.forward {
            let _ = device.adb().args(["forward", "--remove", &format!("tcp:{port}")]).output();
        }
    }
}
