//! Timing of events already visible to the signaling service. No client
//! telemetry, identifiers, or samples of the encrypted data are retained.
use serde_json::{Value, json};
use std::{collections::VecDeque, time::Instant};

const WINDOW: usize = 128;

pub struct Timing {
    requested: Instant,
    accepted: Option<Instant>,
    offered_by_host: Option<bool>,
    exchanged: Option<u64>,
}
impl Timing {
    pub fn start() -> Self {
        Self {
            requested: Instant::now(),
            accepted: None,
            offered_by_host: None,
            exchanged: None,
        }
    }
    pub fn accept(&mut self) {
        self.accepted = Some(Instant::now());
    }
    pub fn signal(&mut self, host: bool, kind: &str) {
        let Some(accepted) = self.accepted else {
            return;
        };
        match kind {
            "offer" if self.offered_by_host.is_none() => self.offered_by_host = Some(host),
            "answer" if self.offered_by_host == Some(!host) && self.exchanged.is_none() => {
                self.exchanged = Some(accepted.elapsed().as_millis() as u64)
            }
            _ => {}
        }
    }
}

#[derive(Default)]
pub struct Recent(VecDeque<(Option<u64>, Option<u64>)>);

impl Recent {
    pub fn finish(&mut self, timing: Timing) {
        let wait = timing
            .accepted
            .map(|t| t.duration_since(timing.requested).as_millis() as u64);
        if self.0.len() == WINDOW {
            self.0.pop_front();
        }
        self.0.push_back((wait, timing.exchanged));
    }
    pub fn snapshot(&self) -> Value {
        let summary = |mut data: Vec<u64>| {
            if data.is_empty() {
                return json!({"count":0});
            }
            data.sort_unstable();
            let n = data.len();
            json!({"count":n,"median_ms":data[(n-1)/2],"p95_ms":data[(n*95).div_ceil(100)-1]})
        };
        json!({"limit":WINDOW,"ended":self.0.len(),
               "accept":summary(self.0.iter().filter_map(|s|s.0).collect()),
               "exchange":summary(self.0.iter().filter_map(|s|s.1).collect())})
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn first_reply_only_and_bounded_samples() {
        let mut history = Recent::default();
        history.finish(Timing::start());
        let mut sample = Timing::start();
        sample.accept();
        sample.signal(false, "answer");
        sample.signal(true, "offer");
        sample.signal(true, "answer");
        assert_eq!(sample.exchanged, None);
        sample.signal(false, "answer");
        assert!(sample.exchanged.is_some());
        history.finish(sample);
        assert_eq!(history.snapshot()["accept"]["count"], 1);
        for millis in 1..=WINDOW {
            let mut timing = Timing::start();
            timing.accept();
            timing.exchanged = Some(millis as u64);
            history.finish(timing);
        }
        let data = history.snapshot();
        assert_eq!(data["ended"], 128);
        assert_eq!(data["exchange"]["median_ms"], 64);
        assert_eq!(data["exchange"]["p95_ms"], 122);
    }
}
