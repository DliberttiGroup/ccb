fun Home() {
  Column {
    Button("Cond", onClick = { if (ready) { nav("Detail") } else { nav("Form") } })
    Button("When", onClick = { when (state) { is Loaded -> { nav("Detail") } else -> nav("Form") } })
    Button("Chain", onClick = { if (a) nav("Detail") else if (b) nav("Form") else nav("Detail") })
    Button("Nested", onClick = { if (ready) { launch { nav("Detail") } } })
    Button("Act", onClick = { if (ready) startActivity(Intent(this, DetailActivity::class.java)) })
    Button("Named", onClick = { onNamed() })
  }
}
fun onNamed(v: View) { if (ready) { nav("Form") } }
fun Detail() {
  Column { Text("Detail") }
}
fun Form() {
  Column { Text("Form") }
}
fun DetailActivity() {
  Column { Text("Detail activity") }
}
