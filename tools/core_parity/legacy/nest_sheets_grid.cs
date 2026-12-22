// From the nest_rhino_lib/nest_sheets.cs constructor.
using System;
using System.Collections.Generic;

namespace nest_rhino_lib
{
    public static class nest_sheets_grid
    {
        public static void grid(List<double> widths, List<double> heights, double[] gap_xy_checked, List<int> row_count,
                                Array sheets, out double[] row_widths_, out double[] row_heights_)
        {
             // Initialize a boolean array to track when to move to the next row
             bool[] move_to_next_row = new bool[sheets.Length];
            int last_bool = 0;

            int current_row = 0;
            int row_index = 0;
            for (int i = 0; i < sheets.Length; i++)
            {
                // Adjust the condition to check if it's time to move to the next row
                if (i == (current_row))
                {
                    move_to_next_row[i] = true;
                    last_bool = i;

                    // Ensure the index is correct by adding the appropriate row count
                    current_row += row_count[row_index % row_count.Count];
                    row_index++;

                }
            }




            //foreach (var item in move_to_next_row)
            //{
            //    Rhino.RhinoApp.WriteLine(item.ToString());
            //}

            // Calculate the total height of the rows

            double current_row_height = 0;
            double total_row_height = 0;
            int start = 0;
            double[] row_heights = new double[sheets.Length];

            for (int i = 0; i < move_to_next_row.Length; i++)
            {


                // Get the maximum row height including the gap between rows
                current_row_height = Math.Max(current_row_height, heights[i % heights.Count]);

                if (move_to_next_row[(i+1)%sheets.Length])
                {

                    //Rhino.RhinoApp.WriteLine(start.ToString() + " " + i.ToString());


                    // Assign the total height to all sheets in the current row
                    int end = (i + 1) % sheets.Length;
                    if (start == last_bool)
                    {
                        end = sheets.Length;
                        //Rhino.RhinoApp.WriteLine("Last");
                    }
                    for (int j = start; j < end; j++)
                    {

                            row_heights[j] = total_row_height;
                    }

                    // Add the current row height to the total height
                    total_row_height += current_row_height;

                    start = i+1;  // Move start to the next row's start position
                }

            }

            // Assign for the last row
            //Rhino.RhinoApp.WriteLine(start.ToString() + " " + move_to_next_row.Length.ToString());
            //for (int j = start; j < move_to_next_row.Length; j++)
            //    row_heights[j] = total_row_height;
    

            //foreach (var item in row_heights)
            //{
            //    Rhino.RhinoApp.WriteLine("Y" + item.ToString());
            //}

            // Calculate the total width of the sheets
            double temp_totalWidth = 0;
            double[] row_widths = new double[sheets.Length];

            for (int i = 0; i < sheets.Length; i++)
            {
                // Reset the total width when moving to the next row
                if (move_to_next_row[i])
                {
                    temp_totalWidth = 0;
                }

                // Add the width of the current sheet and the horizontal gap
          
                temp_totalWidth += widths[i % widths.Count] ;

                // Store the width of the current row
                row_widths[i] = temp_totalWidth - gap_xy_checked[0];
            }

            //foreach (var item in row_widths)
            //{
            //    Rhino.RhinoApp.WriteLine("X" + item.ToString());
            //}
            row_widths_ = row_widths;
            row_heights_ = row_heights;
        }
    }
}
