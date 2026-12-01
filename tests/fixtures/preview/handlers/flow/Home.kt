fun Home() {
  Column {
    Button("Open note", onClick = { nav("Detail") })
    Button("Detail button", onClick = { nav("Form") })
    Button("Named button")
    Button("Activity button")
  }
  namedButton.setOnClickListener(::onOpenClick)
  activityButton.setOnClickListener { startActivity(Intent(this, DetailActivity::class.java)) }
  strayButton.setOnClickListener { nav("Form") }
}
fun onOpenClick(v: View) { nav("Form") }
fun Detail() {
  Column {
    Text("Detail")
  }
}
fun Form() {
  Column {
    Text("Form")
  }
}
fun DetailActivity() {
  Column {
    Text("Detail activity")
  }
}
