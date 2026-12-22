use motorwatch::records::{payload, DecodeError};

const LIMIT_C: u8 = 80;
const _: () = assert!(LIMIT_C > 0);

trait Sink {
    fn record(&mut self, celsius: u8);
}

#[derive(Default)]
struct Report {
    peak: Option<u8>,
    alerts: usize,
}

impl Sink for Report {
    fn record(&mut self, celsius: u8) {
        self.peak = self.peak.max(Some(celsius));
        if celsius >= LIMIT_C {
            self.alerts += 1;
        }
    }
}

impl Report {
    fn display(&self) {
        match self.peak {
            None => println!("Heartbeat"),
            Some(value) => {
                println!("Peak (°C)");
                println!("{value}");
                println!("Readings at or above the limit");
                println!("{}", self.alerts);
            }
        }
    }
}

fn scan<T: Sink>(packet: &[u8], sink: &mut T) -> Result<(), DecodeError> {
    for &reading in payload(packet)? {
        sink.record(reading);
    }
    Ok(())
}

fn main() -> Result<(), DecodeError> {
    let packet = [3, 72, 81, 80, 1, 99];
    let mut report = Report::default();
    scan(&packet, &mut report)?;
    report.display();
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn include_limit_exclude_next_frame() {
        let mut report = Report::default();
        scan(&[3, 72, 81, 80, 1, 99], &mut report).unwrap();
        assert_eq!(report.alerts, 2);
        assert_eq!(report.peak, Some(81));
    }

    #[test]
    fn partial_frame_leaves_report_untouched() {
        let mut report = Report::default();
        assert_eq!(scan(&[2, 95], &mut report), Err(DecodeError::Truncated));
        assert_eq!(report.alerts, 0);
        assert_eq!(report.peak, None);
    }

    #[test]
    fn zero_is_a_reading() {
        let mut report = Report::default();
        scan(&[0], &mut report).unwrap();
        assert_eq!(report.peak, None);
        scan(&[1, 0], &mut report).unwrap();
        assert_eq!(report.peak, Some(0));
    }
}
