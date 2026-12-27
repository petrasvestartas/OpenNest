using System; using System.IO; using System.Linq; using System.Reflection.Metadata; using System.Reflection.PortableExecutable; using System.Security.Cryptography;
foreach (var f in args) {
  using var pe = new PEReader(File.OpenRead(f)); var md = pe.GetMetadataReader();
  Console.WriteLine("== " + Path.GetFileName(f) + " " + md.GetString(md.GetAssemblyDefinition().Name) + " " + md.GetAssemblyDefinition().Version);
  var res = pe.GetSectionData(pe.PEHeaders.CorHeader.ResourcesDirectory.RelativeVirtualAddress);
  foreach (var l in md.ManifestResources.Select(h => md.GetManifestResource(h)).Select(r => { unsafe { var b = res.GetReader((int)r.Offset, 4); int n = b.ReadInt32(); var bytes = res.GetReader((int)r.Offset + 4, n).ReadBytes(n); return "R " + md.GetString(r.Name) + " " + n + " " + Convert.ToHexString(SHA256.HashData(bytes))[..16]; } }).OrderBy(x => x, StringComparer.Ordinal)) Console.WriteLine(l);
  foreach (var l in md.TypeDefinitions.Select(h => md.GetTypeDefinition(h)).SelectMany(t => { var tn = md.GetString(t.Namespace) + "." + md.GetString(t.Name); if (!t.GetDeclaringType().IsNil) tn = md.GetString(md.GetTypeDefinition(t.GetDeclaringType()).Name) + "+" + tn;
      return t.GetMethods().Select(m => { var d = md.GetMethodDefinition(m); var body = d.RelativeVirtualAddress == 0 ? 0 : pe.GetMethodBody(d.RelativeVirtualAddress).GetILBytes()!.Length; return "M " + tn + "::" + md.GetString(d.Name) + " " + d.Attributes + " il " + body; }).Prepend("T " + tn + " " + t.Attributes); }).OrderBy(x => x, StringComparer.Ordinal)) Console.WriteLine(l);
}
