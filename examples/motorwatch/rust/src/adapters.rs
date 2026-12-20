use crate::records::{payload, DecodeError};
use std::{collections::TryReserveError, fs::File, io, path::Path};

pub fn preview(input: &[u8]) -> Option<u8> {
    payload(input).ok()?.first().copied()
}

#[derive(Debug, PartialEq, Eq)]
pub enum CaptureError {
    Invalid(DecodeError),
    AllocationFailed,
}

pub fn capture<'a>(input: &'a [u8], history: &mut Vec<u8>) -> Result<&'a [u8], CaptureError> {
    let data = payload(input).map_err(CaptureError::Invalid)?;
    let size = data.len() + 1;
    history
        .try_reserve(size)
        .map_err(|_| CaptureError::AllocationFailed)?;
    history.extend_from_slice(&input[..size]);
    Ok(data)
}

pub fn enqueue(queue: &mut Vec<Vec<u8>>, batch: Vec<u8>) -> Result<(), TryReserveError> {
    queue.try_reserve(1)?;
    queue.push(batch);
    Ok(())
}

// Unlike the proposed Nex close(), dropping a File cannot report close errors.
pub fn probe(path: &Path) -> io::Result<()> {
    let file = File::open(path)?;
    drop(file);
    Ok(())
}

#[derive(Debug, PartialEq, Eq)]
pub enum ChartError {
    WrongSize,
}

pub fn fahrenheit(celsius: &[f32], dst: &mut [f32]) -> Result<(), ChartError> {
    if dst.len() != celsius.len() {
        return Err(ChartError::WrongSize);
    }
    for (out, &temp) in dst.iter_mut().zip(celsius) {
        *out = temp * 1.8 + 32.0;
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn preview_tolerates_incomplete_frames() {
        assert_eq!(preview(&[0]), None);
        assert_eq!(preview(&[2, 95]), None);
        assert_eq!(preview(&[1, 0]), Some(0));
    }

    #[test]
    fn archive_one_frame_and_keep_live_view() {
        let packet = [3, 72, 81, 80, 1, 99];
        let mut history = vec![0];
        let data = capture(&packet, &mut history).unwrap();
        let mut queue = Vec::new();
        enqueue(&mut queue, history).unwrap();
        assert_eq!(queue[0], [0, 3, 72, 81, 80]);
        assert_eq!(data, [72, 81, 80]);
        assert_eq!(data.as_ptr(), packet[1..].as_ptr());
    }

    #[test]
    fn invalid_frame_preserves_history() {
        let mut history = vec![0];
        assert_eq!(
            capture(&[2, 95], &mut history),
            Err(CaptureError::Invalid(DecodeError::Truncated))
        );
        assert_eq!(history, [0]);
    }

    #[test]
    fn probe_reports_open_errors() {
        let manifest = Path::new(env!("CARGO_MANIFEST_DIR")).join("Cargo.toml");
        probe(&manifest).unwrap();
        assert!(probe(&manifest.join("invalid-child")).is_err());
    }

    #[test]
    fn chart_checks_size_before_writing() {
        let mut short = [1.0];
        assert_eq!(
            fahrenheit(&[0.0, 100.0], &mut short),
            Err(ChartError::WrongSize)
        );
        assert_eq!(short, [1.0]);
        let mut dst = [0.0; 2];
        fahrenheit(&[0.0, 100.0], &mut dst).unwrap();
        assert_eq!(dst, [32.0, 212.0]);
    }
}
