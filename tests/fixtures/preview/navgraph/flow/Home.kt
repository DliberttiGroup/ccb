fun Home() {
  Column {
    Button("A", onClick = { navController.navigate(R.id.detail) })
    Button("B", onClick = { findNavController().navigate(R.id.form) })
    Button("C", onClick = { navController.navigate(R.id.missing) })
    Button("D", onClick = { navController.navigate("Detail") })
    Button("E")
  }
  navController.navigate(R.id.settings)
}
fun Detail() {
  Column { Text("Detail") }
}
fun Form() {
  Column { Text("Form") }
}
fun Settings() {
  Column { Text("Settings") }
}
