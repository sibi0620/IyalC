use std::collections::HashMap;

#[derive(Copy, Clone, Debug, PartialEq, Eq, Hash)]
pub struct SymId(pub u32);

/// String interner for filenames and identifiers to avoid per-token heap duplication.
#[derive(Clone, Debug, Default)]
pub struct Interner {
    strings: Vec<String>,
    map: HashMap<String, SymId>,
}

impl Interner {
    pub fn new() -> Self {
        Self::default()
    }

    pub fn intern(&mut self, s: &str) -> SymId {
        if let Some(&id) = self.map.get(s) {
            return id;
        }
        let id = SymId(self.strings.len() as u32);
        let owned = s.to_string();
        self.map.insert(owned.clone(), id);
        self.strings.push(owned);
        id
    }

    pub fn get(&self, id: SymId) -> &str {
        self.strings.get(id.0 as usize).map(|s| s.as_str()).unwrap_or("")
    }
}
