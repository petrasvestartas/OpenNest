using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Rhino.Geometry;

namespace nest_rhino_lib
{
    public class Typewriter
    {
        static Typewriter()
        {
            Font regularFont = Font.Load(new StringReader(opennest_2.Properties.Resources.regular));
            Font boldFont = Font.Load(new StringReader(opennest_2.Properties.Resources.bold));

            Regular = new Typewriter(regularFont);
            Bold = new Typewriter(boldFont);

            // Regular has a 0 and an 8 with sides so close that they run together in small texts.
            Label = new Typewriter(regularFont);

            foreach (Letter letter in Font.Load(new StringReader(OpenDigits)).Letters)
                Label.Letters[letter.Character] = letter;
        }

        private const string OpenDigits =
            @"<bbfont name=""label"" style=""regular"" version=""1"">
  <letter code=""48"" start=""0.1"" end=""0.6"">
    <path x=""0.15"" y=""0.25""><to x=""0.55"" y=""0.25"" b=""-1"" /><to x=""0.55"" y=""0.75"" /><to x=""0.15"" y=""0.75"" b=""-1"" /><to x=""0.15"" y=""0.25"" /></path>
  </letter>
  <letter code=""56"" start=""0.1"" end=""0.6"">
    <path x=""0.35"" y=""0.55""><to x=""0.55"" y=""0.35"" b=""0.4142135623731"" /><to x=""0.55"" y=""0.25"" /><to x=""0.15"" y=""0.25"" b=""1"" /><to x=""0.15"" y=""0.35"" /><to x=""0.35"" y=""0.55"" b=""0.4142135623731"" /><to x=""0.35"" y=""0.95"" b=""-1"" /><to x=""0.35"" y=""0.55"" b=""-1"" /></path>
  </letter>
</bbfont>";

        public static readonly Typewriter Regular;

        public static readonly Typewriter Bold;

        // Regular with an open 0 and 8, for the numbers on parts.
        public static readonly Typewriter Label;

        public Typewriter(Font font)
        {
            Letters = font.Letters.ToDictionary(o => o.Character);
        }

        private Dictionary<char, Letter> Letters { get; set; }

        public IEnumerable<Curve> Write(
            string text,
            Point3d position,
            Vector3d unitX,
            Vector3d unitY,
            int hAlign,
            int vAlign
        )
        {
            double hSpacing = 0.1;
            double vSpacing = 1.4;

            string[] lines = System.Text.RegularExpressions.Regex.Split(text, "\r\n|\r|\n");

            for (int i = 0; i < lines.Length; i++)
            {
                string line = lines[i];

                List<Letter> lineLetters = new List<Letter>(line.Length);

                foreach (char c in line)
                {
                    Letter letter = default(Letter);

                    if (!Letters.TryGetValue(c, out letter))
                        letter = Letters['\0'];

                    lineLetters.Add(letter);
                }

                double lineWidth =
                    lineLetters.Sum(o => o.Width) + (lineLetters.Count - 1) * hSpacing;

                Point3d linePosition = position;

                switch (vAlign)
                {
                    case 1:
                        linePosition -= (i * vSpacing + 1) * unitY;
                        break;
                    case 2:
                        linePosition += (lines.Length - i - 1) * vSpacing * unitY;
                        break;
                    case 3:
                        linePosition -= i * vSpacing * unitY;
                        break;
                    default:
                        linePosition += ((-1 - 2 * i + lines.Length) * vSpacing - 1) / 2.0 * unitY;
                        break;
                }

                switch (hAlign)
                {
                    case 1:
                        break;
                    case 2:
                        linePosition -= lineWidth * unitX;
                        break;
                    default:
                        linePosition -= lineWidth / 2 * unitX;
                        break;
                }

                foreach (Letter letter in lineLetters)
                {
                    foreach (Curve curve in letter.Write(ref linePosition, unitX, unitY))
                        yield return curve;

                    linePosition += unitX * hSpacing;
                }
            }
        }
    }
}
