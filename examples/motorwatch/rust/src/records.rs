#[derive(Debug, PartialEq, Eq)]
pub enum DecodeError {
    MissingLength,
    Truncated,
}

/// Borrow the first frame's readings. Finish using them before recycling the packet.
///
/// ```compile_fail,E0502
/// use motorwatch::records::payload;
/// let mut packet = vec![1, 81];
/// let readings = payload(&packet).unwrap();
/// packet.clear();
/// println!("{}", readings.len());
/// ```
pub fn payload(input: &[u8]) -> Result<&[u8], DecodeError> {
    let (&count, body) = input.split_first().ok_or(DecodeError::MissingLength)?;

    body.get(..usize::from(count)).ok_or(DecodeError::Truncated)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn missing_header_differs_from_heartbeat() {
        assert_eq!(payload(&[]), Err(DecodeError::MissingLength));
        assert_eq!(payload(&[0]).unwrap(), &[]);
    }

    #[test]
    fn all_length_bytes_respect_frame_boundaries() {
        for count in 0..=u8::MAX {
            let size = usize::from(count);
            let mut packet = vec![count];
            packet.resize(1 + size, 80);
            if size > 0 {
                assert_eq!(payload(&packet[..size]), Err(DecodeError::Truncated));
            }
            packet.extend([1, 99]);
            let data = payload(&packet).unwrap();
            assert_eq!(data.len(), size);
            assert_eq!(data.as_ptr(), packet[1..].as_ptr());
        }
    }
}
