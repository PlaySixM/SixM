//! Optional, process-local diagnostics for a source-built host. One Feed per host session.
//! Share the same Feed between the renderer and its diagnostic consumer.
use std::sync::{Mutex, TryLockError};
use std::time::Instant;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct PresentSample {
    pub sequence: u64,
    pub elapsed_us: u64,
    pub hresult: i32,
    pub thread_id: u32,
}

pub struct Feed {
    start: Instant,
    latest: Mutex<Option<PresentSample>>,
}

#[link(name = "kernel32")]
unsafe extern "system" {
    fn GetCurrentThreadId() -> u32;
}

impl Feed {
    pub fn new() -> Self {
        Self {
            start: Instant::now(),
            latest: Mutex::new(None),
        }
    }

    /// Call after the selected DXGI Present returns. Skip contended samples.
    pub fn record(&self, hresult: i32) {
        let mut slot = match self.latest.try_lock() {
            Ok(slot) => slot,
            Err(TryLockError::WouldBlock) => return,
            Err(TryLockError::Poisoned(error)) => error.into_inner(),
        };
        *slot = Some(PresentSample {
            sequence: slot.as_ref().map_or(1, |s| s.sequence.saturating_add(1)),
            elapsed_us: self.start.elapsed().as_micros().min(u64::MAX as u128) as u64,
            hresult,
            // Win32 takes no parameters and requires no handle ownership.
            thread_id: unsafe { GetCurrentThreadId() },
        });
    }

    pub fn latest(&self) -> Option<PresentSample> {
        *self
            .latest
            .lock()
            .unwrap_or_else(|error| error.into_inner())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reports_results_on_the_calling_thread() {
        let feed = Feed::new();
        assert_eq!(feed.latest(), None);
        feed.record(0);
        let first = feed.latest().unwrap();
        assert_eq!((first.sequence, first.hresult), (1, 0));
        assert_ne!(first.thread_id, 0);
        std::thread::scope(|scope| {
            scope.spawn(|| feed.record(-1)).join().unwrap();
        });
        let second = feed.latest().unwrap();
        assert_eq!((second.sequence, second.hresult), (2, -1));
        assert_ne!(first.thread_id, second.thread_id);
        assert!(second.elapsed_us >= first.elapsed_us);
        assert_eq!(Feed::new().latest(), None);
    }

    #[test]
    fn busy_reader_does_not_block_renderer() {
        let feed = Feed::new();
        let guard = feed.latest.lock().unwrap();
        feed.record(0);
        drop(guard);
        assert_eq!(feed.latest(), None);
    }
}
